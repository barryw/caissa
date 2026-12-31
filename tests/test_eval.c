/* Evaluation tests, for both: it is near 0 at the start, a queen is worth over 600, colours are treated alike,
 * and the state that make and unmake keep is exact. Then for each its own: the network does what eval_curve.c
 * says, and the score of Classic is the one that is worked out here, from the board alone. */
#include "moves.h"
#include "oracle.h"
#include "search.h"
#ifdef EVAL_CLASSIC
#include "classic_weights.h"
#else
#include "curve_weights.h"
#endif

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

#ifdef EVAL_CLASSIC

/* ---- the score once more ---- */

/* From the board alone, by the words of eval_classic.h and with none of the code of eval_classic.c. Files and ranks
 * run from 0 at White's a1; up is where the pawns of a side go. sum gets White's points less Black's. */
static void score_board(const uint8_t *board, int to_move, int sum[2], int *phase)
{
    static const int WEIGHS[7] = { [KNIGHT] = 1, [BISHOP] = 1, [ROOK] = 1, [QUEEN] = 2 };

    int king[2] = { 0, 0 };

    for (int sq = 0; sq < 128; sq++)
        if (!(sq & 0x88) && (board[sq] & 7) == KING) king[board[sq] >> 3] = sq;
    for (int i = 0; i < 2; i++) sum[i] = (to_move ? -1 : 1) * WEIGHT[437][i];
    *phase = 0;
    for (int black = 0; black < 2; black++) {
        int own = black << 3, enemy = own ^ 8, up = black ? -16 : 16, bishops = 0, terms[64], n = 0;
        bool turned = (king[black] & 7) < 4, apart = turned != ((king[!black] & 7) < 4);

#define AT(f, r) ((f) < 0 || (f) > 7 ? EMPTY : board[(black ? 7 - (r) : (r)) << 4 | (f)])   /* as the side sees it */
        for (int f = 0; f < 8; f++)
            for (int r = 0; r < 8; r++) {
                int sq = (black ? 7 - r : r) << 4 | f, type = AT(f, r) & 7, reach = 0, near = 0, ours = 0, theirs = 0;

                if (!type || (AT(f, r) & 8) != own) continue;
                terms[n++] = (type - 1) * 64 + 8 * r + (turned ? 7 - f : f);
                if (apart) terms[n++] = 438 + (type - 1) * 64 + 8 * r + (turned ? 7 - f : f);
                if (type != PAWN && type != KING)
                    for (int from = 0; from < 128; from++)
                        if (!(from & 0x88) && board[from] == (PAWN | enemy) && attacks(board, from, sq)) {
                            terms[n++] = type >= ROOK ? 436 : 435;      /* once, also if two attack it */
                            break;
                        }
                *phase += WEIGHS[type];
                for (int to = 0; to < 128; to++)
                    reach += !(to & 0x88) && attacks(board, sq, to) && !(board[to] && (board[to] & 8) == own);
                for (int i = 1; i < 7; i++) {
                    near += AT(f - 1, i) == (PAWN | own) || AT(f + 1, i) == (PAWN | own);
                    ours += AT(f, i) == (PAWN | own);
                    theirs += AT(f, i) == (PAWN | enemy);
                }
                if (type == PAWN) {
                    bool foremost = true, stopped = false, first = true;
                    for (int i = 1; i < 7; i++) {
                        if (i < r && AT(f, i) == (PAWN | own)) first = false;
                        if (i <= r) continue;
                        if (AT(f, i) == (PAWN | own)) foremost = false;
                        for (int g = f - 1; g <= f + 1; g++) stopped |= AT(g, i) == (PAWN | enemy);
                    }
                    if (foremost && !stopped) terms[n++] = 384 + r - 1;
                    if (foremost && !stopped && r >= 3)
                        for (int whose = 0; whose < 2; whose++) {
                            int k = king[whose ? !black : black], file = abs((k & 7) - f), rank = abs((k >> 4) - ((sq + up) >> 4));
                            for (int i = file > rank ? file : rank; i; i--) terms[n++] = 822 + whose;
                        }
                    if (!near) terms[n++] = 390;
                    if (!first) terms[n++] = 391;
                }
                if (type == BISHOP && ++bishops == 2) terms[n++] = 392;
                if (type == ROOK && !ours) terms[n++] = theirs ? 394 : 393;
                if (type == KING)
                    for (int step = 1; step <= 2; step++)
                        for (int g = -1; g <= 1; g++) {
                            int to = sq + step * up + g;
                            if (!(to & ~0x77) && board[to] == (PAWN | own)) terms[n++] = g ? 396 : 395;
                        }
                if (type == KNIGHT) terms[n++] = 397 + reach;
                if (type == BISHOP) terms[n++] = 406 + reach;
                if (type == ROOK) terms[n++] = 420 + reach;
                CHECK(n <= 64 - 8);
                for (; n; n--)
                    for (int i = 0; i < 2; i++) sum[i] += (black ? -1 : 1) * WEIGHT[terms[n - 1]][i];
            }
#undef AT
    }
    if (*phase > 16) *phase = 16;
}

/* What eval() makes of the sums: the distance from the endgame's, less what is left over 16ths. */
static int blend(int mg, int eg, int phase, int side)
{
    int score = eg + (mg - eg) * phase / 16;

    if (score > 10000) score = 10000;
    if (score < -10000) score = -10000;
    return side == BLACK ? -score : score;
}

static void check_score(const Position *p)
{
    int sum[2], phase;

    score_board(p->board, p->side, sum, &phase);
    CHECK(eval(p) == blend(sum[0], sum[1], phase, p->side));
}

static int count_of(const char *fen, int feature)
{
    Position p = from_fen(fen);
    int8_t count[EVAL_FEATURES];

    eval_features(&p, count);
    return count[feature];
}

static int phase_of(const char *fen)
{
    Position p = from_fen(fen);
    int8_t count[EVAL_FEATURES];

    return eval_features(&p, count);
}

/* Each feature on a position where its count is known. */
static void test_features(void)
{
    static const struct { const char *fen; int feature, count; } CASES[] = {
        { "4k3/8/8/8/8/2N5/8/4K3 w - - 0 1", F_SQUARE + 1 * 64 + 18, 1 },
        { "4k3/8/2n5/8/8/8/8/4K3 w - - 0 1", F_SQUARE + 1 * 64 + 18, -1 },
        /* passed: free, stopped from beside, stopped ahead, passed by, level */
        { "4k3/8/8/3P4/8/8/8/4K3 w - - 0 1", F_PASSED + 3, 1 },
        { "4k3/2p5/8/3P4/8/8/8/4K3 w - - 0 1", F_PASSED + 3, 0 },
        { "4k3/3p4/8/3P4/8/8/8/4K3 w - - 0 1", F_PASSED + 3, 0 },
        { "4k3/8/8/3P4/8/2p5/8/4K3 w - - 0 1", F_PASSED + 3, 1 },
        { "4k3/8/8/3P4/8/2p5/8/4K3 w - - 0 1", F_PASSED + 4, -1 },
        { "4k3/8/8/2pP4/8/8/8/4K3 w - - 0 1", F_PASSED + 3, 1 },
        { "4k3/8/8/2pP4/8/8/8/4K3 w - - 0 1", F_PASSED + 2, -1 },
        { "4k3/P7/8/8/8/8/7p/4K3 w - - 0 1", F_PASSED + 5, 0 },
        { "4k3/P7/8/8/8/8/P7/4K3 w - - 0 1", F_PASSED + 5, 1 },
        { "4k3/P7/8/8/8/8/P7/4K3 w - - 0 1", F_PASSED + 0, 0 },      /* only the foremost */
        { "4k3/8/8/8/8/8/P7/4K3 w - - 0 1", F_PASSED + 0, 1 },
        { "4k3/7p/8/8/8/8/P7/4K3 w - - 0 1", F_PASSED + 0, 0 },      /* files do not wrap */
        /* isolated and doubled */
        { "4k3/8/8/8/8/P7/P2PP2P/4K3 w - - 0 1", F_ISOLATED, 3 },
        { "4k3/8/8/8/P7/P7/P2PP2P/4K3 w - - 0 1", F_DOUBLED, 2 },
        { "4k3/pp6/p7/8/8/8/8/4K3 w - - 0 1", F_DOUBLED, -1 },
        { "4k3/pp6/p7/8/8/8/8/4K3 w - - 0 1", F_ISOLATED, 0 },
        { "4k3/8/8/8/8/8/8/2B1KB2 w - - 0 1", F_BISHOP_PAIR, 1 },
        { "4k3/8/8/8/8/8/8/2B1K3 w - - 0 1", F_BISHOP_PAIR, 0 },
        { "2b1kb2/8/8/8/8/8/2B5/2B1KB2 w - - 0 1", F_BISHOP_PAIR, 0 },
        /* rook files */
        { "4k3/8/8/8/8/8/7P/R3K3 w - - 0 1", F_ROOK_OPEN, 1 },
        { "4k3/p7/8/8/8/8/7P/R3K3 w - - 0 1", F_ROOK_OPEN, 0 },
        { "4k3/p7/8/8/8/8/7P/R3K3 w - - 0 1", F_ROOK_HALF_OPEN, 1 },
        { "4k3/p7/8/8/8/8/P7/R3K3 w - - 0 1", F_ROOK_HALF_OPEN, 0 },
        { "r3k3/8/8/8/8/8/P7/4K3 w - - 0 1", F_ROOK_HALF_OPEN, -1 },
        /* shelter: g1 with f2 g2 h3, and h4 too far; black mirrored; edges */
        { "4k3/8/8/8/7P/7P/5PP1/6K1 w - - 0 1", F_SHELTER, 1 },
        { "4k3/8/8/8/7P/7P/5PP1/6K1 w - - 0 1", F_SHELTER + 1, 2 },
        { "6k1/5ppp/8/8/8/8/8/4K3 w - - 0 1", F_SHELTER + 1, -2 },
        { "4k3/8/8/8/8/8/PP5P/K7 w - - 0 1", F_SHELTER + 1, 1 },
        { "4k3/8/8/8/8/8/P5PP/7K w - - 0 1", F_SHELTER + 1, 1 },
        { "K7/8/1P6/P3k3/8/8/8/8 w - - 0 1", F_SHELTER + 1, 0 },     /* behind the king */
        /* mobility: an own piece stops a line before it, an enemy's on it */
        { "4k3/8/8/8/8/8/8/N3K3 w - - 0 1", F_KNIGHT_MOBILITY + 2, 1 },
        { "4k3/8/8/8/3N4/1P6/8/4K3 w - - 0 1", F_KNIGHT_MOBILITY + 7, 1 },
        { "4k3/8/8/8/3N4/1p6/8/4K3 w - - 0 1", F_KNIGHT_MOBILITY + 8, 1 },
        { "4k3/8/8/8/3B4/8/8/4K3 w - - 0 1", F_BISHOP_MOBILITY + 13, 1 },
        { "4k3/8/1p6/8/3B4/2P5/8/4K3 w - - 0 1", F_BISHOP_MOBILITY + 9, 1 },
        { "4k3/8/8/8/3R4/8/8/4K3 w - - 0 1", F_ROOK_MOBILITY + 14, 1 },
        { "4k3/8/3p4/8/1P1R4/8/8/4K3 w - - 0 1", F_ROOK_MOBILITY + 10, 1 },
        { "4k3/8/8/8/3r4/8/8/4K3 w - - 0 1", F_ROOK_MOBILITY + 14, -1 },
        /* attacked by a pawn: twice counts once, a pawn's own side and the wrong way do not */
        { "4k3/8/8/2p1p3/3N4/8/8/4K3 w - - 0 1", F_PAWN_HITS, 1 },
        { "4k3/8/8/2p5/3Q4/8/8/4K3 w - - 0 1", F_PAWN_HITS + 1, 1 },
        { "4k3/8/8/2P5/3R4/8/8/4K3 w - - 0 1", F_PAWN_HITS + 1, 0 },
        { "4k3/8/8/8/3B4/2p5/8/4K3 w - - 0 1", F_PAWN_HITS, 0 },
        { "4k3/8/8/3b4/2P5/8/8/4K3 w - - 0 1", F_PAWN_HITS, -1 },
        { "4k3/8/8/p7/7N/8/8/4K3 w - - 0 1", F_PAWN_HITS, 0 },       /* files do not wrap */
        { "4k3/8/8/8/8/8/8/4K3 w - - 0 1", F_TEMPO, 1 },
        { "4k3/8/8/8/8/8/8/4K3 b - - 0 1", F_TEMPO, -1 },
        /* the files are turned for a king on a to d; the second set counts when the kings are on two wings */
        { "3k4/8/8/8/8/2N5/8/3K4 w - - 0 1", F_SQUARE + 1 * 64 + 21, 1 },
        { "3k4/8/8/8/8/2N5/8/3K4 w - - 0 1", F_WINGS + 1 * 64 + 21, 0 },
        { "3k4/8/8/8/8/2N5/8/4K3 w - - 0 1", F_SQUARE + 1 * 64 + 18, 1 },
        { "3k4/8/8/8/8/2N5/8/4K3 w - - 0 1", F_WINGS + 1 * 64 + 18, 1 },
        { "4k3/8/2n5/8/8/8/8/3K4 w - - 0 1", F_WINGS + 1 * 64 + 18, -1 },
        /* kings to the square before a passed pawn, from the fourth rank */
        { "7k/8/8/8/P7/8/8/4K3 w - - 0 1", F_PASSED_KINGS, 4 },
        { "7k/8/8/8/P7/8/8/4K3 w - - 0 1", F_PASSED_KINGS + 1, 7 },
        { "7k/8/8/8/8/P7/8/4K3 w - - 0 1", F_PASSED_KINGS, 0 },
        { "7k/8/8/K7/P7/8/8/8 w - - 0 1", F_PASSED_KINGS, 0 },
        { "7k/8/8/7p/8/8/8/K7 w - - 0 1", F_PASSED_KINGS, -4 },
        { "7k/1p6/8/8/P7/8/8/4K3 w - - 0 1", F_PASSED_KINGS, 0 },
    };

    for (size_t i = 0; i < sizeof CASES / sizeof *CASES; i++)
        if (count_of(CASES[i].fen, CASES[i].feature) != CASES[i].count) {
            fprintf(stderr, "%s: feature %d is %d, not %d\n", CASES[i].fen, CASES[i].feature,
                    count_of(CASES[i].fen, CASES[i].feature), CASES[i].count);
            exit(1);
        }
    CHECK(phase_of(START) == PHASE_MAX);
    CHECK(phase_of("4k3/pppppppp/8/8/8/8/8/4K3 w - - 0 1") == 0);
    CHECK(phase_of("rq2k3/8/8/8/8/8/8/2B1K1N1 w - - 0 1") == 5);
    CHECK(phase_of("qqqqk3/qqq5/8/8/8/8/QQQ5/QQQQ1K2 w - - 0 1") == PHASE_MAX);
}

/* The taper and the limit over the whole range that test_bounds allows. */
static void test_taper(void)
{
    static const char *const FEN[] = {      /* phases 0 to 16, White less Black near 0 */
        "4k3/8/8/8/8/8/8/4K3 w - - 0 1", "4k3/8/8/8/8/8/8/N3K3 w - - 0 1",
        "n3k3/8/8/8/8/8/8/N3K3 b - - 0 1", "nn2k3/8/8/8/8/8/8/N3K3 w - - 0 1",
        "nn2k3/8/8/8/8/8/8/NN2K3 b - - 0 1", "nnr1k3/8/8/8/8/8/8/NN2K3 w - - 0 1",
        "nnr1k3/8/8/8/8/8/8/NNR1K3 b - - 0 1", "nnr1kb2/8/8/8/8/8/8/NNR1K3 w - - 0 1",
        "nnr1kb2/8/8/8/8/8/8/NNR1KB2 b - - 0 1", "nnr1kbb1/8/8/8/8/8/8/NNR1KB2 w - - 0 1",
        "nnrqkb2/8/8/8/8/8/8/NNR1KB2 b - - 0 1", "nnrqkbb1/8/8/8/8/8/8/NNR1KB2 w - - 0 1",
        "nnrqkb2/8/8/8/8/8/8/NNRQKB2 b - - 0 1", "nnrqkbb1/8/8/8/8/8/8/NNRQKB2 w - - 0 1",
        "nnrqkbb1/8/8/8/8/8/8/NNRQKBB1 b - - 0 1", "nnrqkbbr/8/8/8/8/8/8/NNRQKBB1 w - - 0 1",
        "nnrqkbbr/8/8/8/8/8/8/NNRQKBBR b - - 0 1",
    };
    static const int SUM[] = { -16383, -16382, -10001, -9999, -1000, -17, -1, 0, 1, 16, 777,
                               9999, 10000, 12345, 16383 };
    enum { N = sizeof SUM / sizeof *SUM };

    for (int phase = 0; phase <= PHASE_MAX; phase++) {
        Position p = from_fen(FEN[phase]);
        int now[2], counted;

        score_board(p.board, p.side, now, &counted);
        CHECK(counted == phase);
        for (int i = 0; i < N * N; i++) {
            Position q = p;
            q.eval.mg += SUM[i / N] - now[0];
            q.eval.eg += SUM[i % N] - now[1];
            CHECK(eval(&q) == blend(SUM[i / N], SUM[i % N], phase, q.side));
        }
    }
}

static int most(const int16_t w[][2], int n, int phase, int direction)
{
    int best = w[0][phase] * direction;
    for (int i = 1; i < n; i++)
        if (w[i][phase] * direction > best) best = w[i][phase] * direction;
    return best;
}

/* A piece's greatest weight of a square, with the kings on the same wing or on two. */
static int square_most(int type, int phase, int direction)
{
    int best = INT16_MIN;
    for (int i = F_SQUARE + (type - 1) * 64; i < F_SQUARE + type * 64; i++)
        for (int apart = 0; apart < 2; apart++) {
            int w = (WEIGHT[i][phase] + apart * WEIGHT[F_WINGS - F_SQUARE + i][phase]) * direction;
            if (w > best) best = w;
        }
    return best;
}

/* The ranges the comment in eval_classic.c promises. For each side, every piece is
 * taken at its best (or worst) square, mobility and file, whether or not one
 * position has them all: the starting pieces, eight more of the piece that adds
 * most, and the king. A piece that would bring the total back is left out. */
static void test_bounds(void)
{
    for (int phase = 0; phase < 2; phase++) {
        int range = 0;
        for (int direction = 1; direction >= -1; direction -= 2) {
            static const int STARTING[7] = { [KNIGHT] = 2, [BISHOP] = 2, [ROOK] = 2, [QUEEN] = 1 };
            int value[7], extra = 0, total;
            int one[] = { F_ISOLATED, F_DOUBLED }, gain;

            for (int type = PAWN; type <= KING; type++)
                value[type] = square_most(type, phase, direction);
            gain = most(&WEIGHT[F_PASSED], 6, phase, direction);
            if (gain > 0) value[PAWN] += gain;
            for (int i = 0; i < 2; i++) {
                gain = WEIGHT[one[i]][phase] * direction;
                if (gain > 0) value[PAWN] += gain;
            }
            for (int i = 0; i < 2; i++) {       /* no distance is over 7 */
                gain = 7 * WEIGHT[F_PASSED_KINGS + i][phase] * direction;
                if (gain > 0) value[PAWN] += gain;
            }
            gain = most(&WEIGHT[F_SHELTER], 2, phase, direction);
            if (gain > 0) value[PAWN] += gain;
            value[KNIGHT] += most(&WEIGHT[F_KNIGHT_MOBILITY], 9, phase, direction);
            value[BISHOP] += most(&WEIGHT[F_BISHOP_MOBILITY], 14, phase, direction);
            value[ROOK] += most(&WEIGHT[F_ROOK_MOBILITY], 15, phase, direction);
            gain = most(&WEIGHT[F_ROOK_OPEN], 2, phase, direction);     /* open or half-open */
            if (gain > 0) value[ROOK] += gain;
            for (int type = KNIGHT; type <= QUEEN; type++) {
                gain = WEIGHT[F_PAWN_HITS + (type >= ROOK)][phase] * direction;
                if (gain > 0) value[type] += gain;
            }

            total = value[KING];
            gain = WEIGHT[F_BISHOP_PAIR][phase] * direction;
            if (gain > 0) total += gain;
            for (int type = PAWN; type < KING; type++) {
                if (value[type] > 0) total += STARTING[type] * value[type];
                if (value[type] > extra) extra = value[type];
            }
            range += total + 8 * extra;
        }
        range += abs(WEIGHT[F_TEMPO][phase]);
        printf("%s sum: at most %d\n", phase ? "endgame" : "middlegame", range);
        CHECK(range < 16384);
    }
}

/* A king that crosses the middle, also by castling, turns the board for its side and may part the kings. */
static void test_wings(void)
{
    static const struct { const char *fen; uint8_t from, to; bool turns; } CASES[] = {
        { "r3k2r/pppq1ppp/2npbn2/4p3/4P3/2NPBN2/PPPQ1PPP/R3K2R w KQkq - 0 1", 0x04, 0x02, true },
        { "r3k2r/pppq1ppp/2npbn2/4p3/4P3/2NPBN2/PPPQ1PPP/R3K2R w KQkq - 0 1", 0x04, 0x06, false },
        { "r3k2r/pppq1ppp/2npbn2/4p3/4P3/2NPBN2/PPPQ1PPP/2KR3R b kq - 0 1", 0x74, 0x72, true },
        { "8/8/4k3/2p5/4K3/6P1/8/8 w - - 0 1", 0x34, 0x33, true },
        { "8/8/4k3/2p1p3/3K4/6P1/8/8 w - - 0 1", 0x33, 0x44, true },        /* with a capture */
        { "8/8/4k3/2p5/4K3/6P1/8/8 w - - 0 1", 0x34, 0x35, false },
    };
    for (size_t i = 0; i < sizeof CASES / sizeof *CASES; i++) {
        Position p = from_fen(CASES[i].fen), before = p;
        uint8_t us = p.side;

        pos_make(&p, move_new(CASES[i].from, CASES[i].to, 0));
        CHECK((p.eval.turn[us] != before.eval.turn[us]) == CASES[i].turns);
        check_incremental(&p);
        check_score(&p);
        pos_unmake(&p);
        check_same(&p, &before);
    }
}

/* What eval_keep noted at a ply is there after the moves that follow it, and the plies after it have it too, changed
 * by what was captured. */
static void test_rest(void)
{
    int captures = 0, kept = 0;

    for (int game = 0; game < 200; game++) {
        Position p = from_fen(PERFT[game % N_PERFT].fen);
        int8_t rest[MAX_PLY + 1];

        for (int ply = 0; ply < MAX_PLY; ply++) {
            Move moves[MAX_MOVES], m;
            int n = legal_moves(&p, moves), full = eval(&p), near;
            uint8_t captured;

            CHECK(eval_keep(&p) == full);
            rest[ply] = p.rest[ply];
            near = eval_estimate(&p);
            if (abs(p.rest[ply]) < 127) {
                CHECK(abs(near - full) <= 1);
                kept++;
            }
            if (!n) break;
            m = moves[rnd(n)];
            captured = p.board[move_to(m)] ? p.board[move_to(m)] : move_to(m) == p.ep && PIECE_TYPE(p.board[move_from(m)]) == PAWN ? PAWN | (p.side ^ 1) << 3 : EMPTY;
            pos_make(&p, m);
            captures += captured != EMPTY;
            if (captured == EMPTY || abs(rest[ply]) > 80) CHECK(captured || p.rest[ply + 1] == rest[ply]);
            else CHECK((p.rest[ply + 1] > rest[ply]) == (PIECE_SIDE(captured) == BLACK));
        }
        while (p.ply) {
            CHECK(p.rest[p.ply - 1] == rest[p.ply - 1]);
            pos_unmake(&p);
        }
        pos_make_null(&p);
        CHECK(p.rest[1] == rest[0]);
    }
    CHECK(captures > 200 && kept > 2000);
}

/* A rest that is out of range is the nearest that a byte holds. */
static void test_rest_limits(void)
{
    Position p = from_fen("r3k3/8/8/8/8/8/8/R3K3 w - - 0 1");

    p.rest[0] = 120;
    pos_make(&p, move_new(0x00, 0x70, 0));
    CHECK(p.rest[1] == 127);
    pos_unmake(&p);
    p.side = BLACK;
    p.rest[0] = -120;
    pos_make(&p, move_new(0x70, 0x00, 0));
    CHECK(p.rest[1] == -128);
}

/* Emptying the cache changes nothing, search_clear empties it, and it saves work. */
static void check_cache(const Position *p)
{
    int warm = eval(p);
    uint32_t misses;

    search_clear();
    misses = eval_pawn_misses;
    CHECK(eval(p) == warm);
    CHECK(eval_pawn_misses - misses == (p->eval.pawn_key != 0));
    CHECK(eval(p) == warm);
    CHECK(eval_pawn_misses - misses == (p->eval.pawn_key != 0));
}

/* Goes through pawn structures twice without emptying the cache, so each entry
 * is overwritten many times, and compares with an empty cache. */
static void test_cache(void)
{
    enum { N = 2000 };
    static Position positions[N];
    static int cold[N];
    uint32_t misses;

    for (int i = 0; i < N; ) {
        Position p = from_fen(START);
        for (int ply = 0; ply < 100 && i < N; ply++) {
            Move moves[MAX_MOVES];
            int n = legal_moves(&p, moves);
            if (!n) break;
            pos_commit(&p, moves[rnd(n)]);
            eval_clear();
            cold[i] = eval(&p);
            positions[i++] = p;
        }
    }
    eval_clear();
    misses = eval_pawn_misses;
    for (int i = 0; i < 2 * N; i++) CHECK(eval(&positions[i % N]) == cold[i % N]);
    misses = eval_pawn_misses - misses;
    printf("pawn cache: %u of %d looks missed\n", (unsigned)misses, 2 * N);
    CHECK(misses > CACHE_ENTRIES && misses < 2 * N);
}

/* Two pawn structures with the same key: the second one gets the first one's passed pawn on the d-file,
 * where it has no pawn. That may cost a wrong score but not an endless search for the pawn. */
static void test_false_hit(void)
{
    Position first = from_fen("4k3/8/3P4/8/P7/4p3/P7/4K3 w - - 0 1"), second = from_fen("4k3/7p/8/8/8/8/pP3P2/4K3 w - - 0 1");
    uint32_t misses;

    CHECK(first.eval.pawn_key == second.eval.pawn_key);
    eval_clear();
    eval(&first);
    misses = eval_pawn_misses;
    eval(&second);
    CHECK(eval_pawn_misses == misses);
}

/* More pieces than a game has: all that a FEN may bring. */
static void test_crowds(void)
{
    static const char *const FEN[] = {
        "R6R/3Q4/1Q4Q1/4Q3/2Q4Q/Q4Q2/pp1Q4/kBNN1KB1 w - - 0 1", "4k3/pp6/8/8/8/8/QQQQQRBN/QQQQKBNR b - - 0 1",
        "nnnnk3/nnnnnn2/rrbb3q/8/8/RRBB3Q/NNNNNN2/NNNNK3 w - - 0 1", "rrrrk3/rrrrrr2/nnbb3q/8/8/BBBBBB2/BBBB4/NNRRKQ2 b - - 0 1",
    };
    for (size_t i = 0; i < sizeof FEN / sizeof *FEN; i++) {
        Position p = from_fen(FEN[i]);
        check_score(&p);
        check_mirror(&p);
    }
}

/* A search finds the same after search_clear, whatever was searched before. */
static void test_nothing_is_carried_over(void)
{
    Limits limits = { .nodes = 3000 };
    Result first, again;
    Position p = from_fen(PERFT[1].fen), q = from_fen(PERFT[4].fen);

    search_clear();
    search(&p, &limits, &first);
    search(&q, &limits, &again);
    search_clear();
    search(&p, &limits, &again);
    CHECK(first.best == again.best && first.score == again.score && first.nodes == again.nodes && first.depth == again.depth);
}

#else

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

#endif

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
#ifdef EVAL_CLASSIC
            check_score(&p);
            if (i % 8 == 0) check_cache(&p);
#endif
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
#ifdef EVAL_CLASSIC
    test_features();
    test_taper();
    test_bounds();
    test_wings();
    test_rest();
    test_rest_limits();
    test_cache();
    test_false_hit();
    test_crowds();
    test_nothing_is_carried_over();
#else
    test_curve_bounds();
    test_curve_output();
    test_king_half();
#endif
    test_random_games();
    printf("test_eval: ok\n");
    return 0;
}
