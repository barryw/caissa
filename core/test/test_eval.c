/* Evaluation tests. Those under EVAL_SEED, EVAL_HAND, EVAL_NET or EVAL_CURVE are about that
 * evaluation alone. The others hold for every evaluation: it is 0 at the start (a
 * network may see a small bonus for the move), a queen is worth over 600, colours
 * are treated alike, and the state that make and unmake keep is exact. */
#include "moves.h"
#include "oracle.h"
#include "search.h"

#ifdef EVAL_HAND
#include "hand_weights.h"
#endif
#ifdef EVAL_NET
#include NET_WEIGHTS
#endif
#ifdef EVAL_CURVE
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
#if defined EVAL_NET || defined EVAL_CURVE
    printf("start: %d\n", eval_fen(START));
    CHECK(abs(eval_fen(START)) <= 100);
#else
    CHECK(eval_fen(START) == 0);
#endif
}

static void test_extra_queen(void)
{
    CHECK(eval_fen("rnb1kbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1") > 600);
    CHECK(eval_fen("rnb1kbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR b KQkq - 0 1") < -600);
}

#ifdef EVAL_SEED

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

#endif

#ifdef EVAL_HAND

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

/* White's middlegame and endgame sums and the phase, from the weights. */
static uint8_t sums_of(const Position *p, int sum[2])
{
    int8_t count[EVAL_FEATURES];
    uint8_t phase = eval_features(p, count);

    sum[0] = sum[1] = 0;
    for (int i = 0; i < EVAL_FEATURES; i++)
        for (int j = 0; j < 2; j++) sum[j] += count[i] * WEIGHT[i][j];
    return phase;
}

/* eval() is the tapered dot product of features and weights, within 1cp. */
static void check_dot_product(const Position *p)
{
    int sum[2];
    uint8_t phase = sums_of(p, sum);
    double score = sum[1] + (sum[0] - sum[1]) * phase / 16.0;

    if (score > 10000) score = 10000;
    if (score < -10000) score = -10000;
    if (p->side == BLACK) score = -score;
    CHECK(eval(p) > score - 1 && eval(p) < score + 1);
}

/* The taper and the limit over the whole range test_bounds allows. */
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
        int now[2];

        CHECK(sums_of(&p, now) == phase);
        for (int i = 0; i < N * N; i++) {
            int mg = SUM[i / N], eg = SUM[i % N], magnitude = abs(mg - eg) * phase / 16, score;
            Position q = p;

            q.eval.mg += mg - now[0];
            q.eval.eg += eg - now[1];
            score = q.side == WHITE ? eval(&q) : -eval(&q);
            if (score == 10000 || score == -10000) {
                CHECK(sign(score) * (eg + sign(mg - eg) * magnitude) > 9998);
                continue;
            }
            /* Exact but for rounding toward eg, by less than 1. */
            CHECK(abs(score) < 10000);
            magnitude -= abs(score - eg);
            CHECK(magnitude == 0 || magnitude == 1);
            if (mg != eg && score != eg) CHECK(sign(score - eg) == sign(mg - eg));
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

/* The ranges the comment in eval_hand.c promises. For each side, every piece is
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
                value[type] = most(&WEIGHT[F_SQUARE + (type - 1) * 64], 64, phase, direction);
            gain = most(&WEIGHT[F_PASSED], 6, phase, direction);
            if (gain > 0) value[PAWN] += gain;
            for (int i = 0; i < 2; i++) {
                gain = WEIGHT[one[i]][phase] * direction;
                if (gain > 0) value[PAWN] += gain;
            }
            gain = most(&WEIGHT[F_SHELTER], 2, phase, direction);
            if (gain > 0) value[PAWN] += gain;
            value[KNIGHT] += most(&WEIGHT[F_KNIGHT_MOBILITY], 9, phase, direction);
            value[BISHOP] += most(&WEIGHT[F_BISHOP_MOBILITY], 14, phase, direction);
            value[ROOK] += most(&WEIGHT[F_ROOK_MOBILITY], 15, phase, direction);
            gain = most(&WEIGHT[F_ROOK_OPEN], 2, phase, direction);     /* open or half-open */
            if (gain > 0) value[ROOK] += gain;

            total = value[KING];
            gain = WEIGHT[F_BISHOP_PAIR][phase] * direction;
            if (gain > 0) total += gain;
            for (int type = PAWN; type < KING; type++) {
                if (value[type] > 0) total += STARTING[type] * value[type];
                if (value[type] > extra) extra = value[type];
            }
            range += total + 8 * extra;
        }
        printf("%s sum: at most %d\n", phase ? "endgame" : "middlegame", range);
        CHECK(range < 16384);
    }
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
    CHECK(misses > 64 && misses < 2 * N);
}

#endif

#ifdef EVAL_NET

/* PRODUCT[n + 127] is n * n / 4 / 2^NET_SHIFT, rounded to nearest, halves up. So
 * the difference of two entries is within 1 of the product it stands for. */
static void test_products(void)
{
    CHECK(sizeof PRODUCT / sizeof *PRODUCT == 127 + 254 + 1);
    for (int n = -127; n <= 254; n++)
        CHECK(PRODUCT[n + 127] == (n * n + (2 << NET_SHIFT)) / (4 << NET_SHIFT));
    for (int a = 0; a <= 127; a++)
        for (int v = -127; v <= 127; v++) {
            int product = PRODUCT[a + v + 127] - PRODUCT[a - v + 127];
            CHECK(abs(product * (1 << NET_SHIFT) - a * v) <= 1 << NET_SHIFT);
        }
}

/* No 16-bit sum can overflow, whatever the order of its additions.
 *
 * Accumulators: a side never has more than a king and 15 other pieces, also
 * halfway through a move or a reset, when it has fewer. Each is taken at the
 * greatest weight any piece and square give it, or at 0 when that adds nothing.
 *
 * Output: each term is taken at the activation that makes it greatest. The bound
 * also holds for every partial sum. */
static void test_net_bounds(void)
{
    enum { OTHERS = 5 * 64 };
    int widest = 0, output = abs(OUTPUT_BIAS);

    for (int unit = 0; unit < NET_HIDDEN; unit++)
        for (int direction = 1; direction >= -1; direction -= 2) {
            int total = abs(BIAS[unit]);
            for (int owner = 0; owner < 2; owner++) {
                int other = 0, king = 0;
                for (int i = 0; i < 6 * 64; i++) {
                    int w = WEIGHT[owner * 6 * 64 + i][unit] * direction;
                    int *most = i < OTHERS ? &other : &king;
                    if (w > *most) *most = w;
                }
                total += king + 15 * other;
            }
            if (total > widest) widest = total;
        }
    for (int i = 0; i < 2 * NET_HIDDEN; i++) {
        int v = OUTPUT[i / NET_HIDDEN][i % NET_HIDDEN], most = 0;
        CHECK(v >= -127);
        for (int a = 0; a <= 127; a++) {
            int term = abs(PRODUCT[a + v + 127] - PRODUCT[a - v + 127]);
            if (term > most) most = term;
        }
        output += most;
    }
    printf("net: %d bytes; accumulators within %d, output sum within %d\n",
           (int)(sizeof WEIGHT + sizeof BIAS + sizeof OUTPUT + sizeof OUTPUT_BIAS + sizeof PRODUCT),
           widest, output);
    CHECK(widest <= INT16_MAX);
    CHECK(output <= 10000);     /* so eval() needs no limit */
}

/* The output layer on accumulators that no position gives: both ends of the
 * activation and of int16_t. */
static void test_output(void)
{
    static const int16_t VALUE[] = { INT16_MIN, -1, 0, 1, 64, 126, 127, 128, INT16_MAX };
    Position p = from_fen(START);

    for (int round = 0; round < 20000; round++) {
        int sum = OUTPUT_BIAS;
        p.side = round & 1;
        for (int i = 0; i < 2 * NET_HIDDEN; i++) {
            int own = i < NET_HIDDEN, unit = i % NET_HIDDEN, v = OUTPUT[!own][unit], x;
            /* Rounds 0 to 3 drive every term up or down as far as it goes. */
            x = round < 4 ? ((v > 0) == (round < 2) ? INT16_MAX : INT16_MIN) : VALUE[rnd(9)];
            p.eval.sum[own ? p.side : p.side ^ 1][unit] = x;
            x = x < 0 ? 0 : x > 127 ? 127 : x;
            sum += PRODUCT[x + v + 127] - PRODUCT[x - v + 127];
        }
        CHECK(eval(&p) == sum);
    }
}

#endif

#ifdef EVAL_CURVE

/* What the 6502 code takes for granted: bytes, and for the units with half a table that nothing
 * below 0 counts. And no sum leaves 16 bits; see test_net_bounds for how the pieces are counted. */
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
#ifdef EVAL_HAND
            check_dot_product(&p);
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
#ifdef EVAL_SEED
    test_saturation();
    test_centre();
    test_king_square();
#endif
#ifdef EVAL_HAND
    test_features();
    test_taper();
    test_bounds();
    test_cache();
#endif
#ifdef EVAL_NET
    test_products();
    test_net_bounds();
    test_output();
#endif
#ifdef EVAL_CURVE
    test_curve_bounds();
    test_curve_output();
    test_king_half();
#endif
    test_random_games();
    printf("test_eval: ok\n");
    return 0;
}
