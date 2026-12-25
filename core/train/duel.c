/* Games between two sets of weights of the network of 8 units, or with CURVE of that with
 * response curves, for tune_net.py.
 *
 * Reads from standard input, until it ends: uint64 seed, uint32 pairs, uint32 nodes per move,
 * then the two sets, each as in Weights below. Answers each time with three uint32: games won,
 * drawn and lost by the first set. Each opening, random as in `model gen`, is played twice with
 * colours swapped. As in run_match.py a side a rook ahead for 10 half-moves has won. Before every
 * search the engine forgets the one before, which was the opponent's.
 *
 * tune_net.py builds it. */
#define _POSIX_C_SOURCE 200809L
#include <stdint.h>

#ifdef CURVE
#define CURVE_WEIGHTS "duel_weights.h"
#include "eval_curve.c"
#else
#define NET_WEIGHTS "duel_weights.h"
#include "eval_net.c"
#endif
#define is_quiet is_quiet_move          /* main.c has another */
#include "search.c"
#undef is_quiet
#define main model_main
#include "main.c"
#undef main

typedef struct {
    int8_t weight[768][8];
    int16_t bias[8];
#ifdef CURVE
    int8_t sign[8];
    uint8_t whole[4][256], half[4][128];
#else
    int8_t output[2][8];
#endif
    int16_t output_bias;
} Weights;
#ifdef CURVE
_Static_assert(sizeof(Weights) == 6144 + 16 + 8 + 1536 + 2, "no gaps: Python writes it");
#else
_Static_assert(sizeof(Weights) == 6144 + 16 + 16 + 2, "no gaps: Python writes it");
#endif

static void use(const Weights *w, Position *p)
{
    memcpy(WEIGHT, w->weight, sizeof WEIGHT);
    memcpy(BIAS, w->bias, sizeof BIAS);
#ifdef CURVE
    memcpy(SIGN, w->sign, sizeof SIGN);
    memcpy(WHOLE, w->whole, sizeof WHOLE);
    memcpy(HALF, w->half, sizeof HALF);
#else
    memcpy(OUTPUT, w->output, sizeof OUTPUT);
#endif
    OUTPUT_BIAS = w->output_bias;
    eval_reset(p);
}

static int material(const Position *p)
{
    static const int8_t WORTH[8] = { [PAWN] = 1, [KNIGHT] = 3, [BISHOP] = 3, [ROOK] = 5, [QUEEN] = 9 };
    int sum = 0;

    for (int side = 0; side < 2; side++)
        for (int i = 1; i < 16; i++)
            if (p->list_sq[side][i] != NONE)
                sum += (side == WHITE ? 1 : -1) * WORTH[PIECE_TYPE(p->list_piece[side][i])];
    return sum;
}

/* 0 White lost, 1 draw, 2 White won. set: whose weights play White and Black. */
static uint8_t play_duel(Game *game, uint64_t random, const Weights *const set[2], const Limits *limits)
{
    Position p;
    Result found;
    uint8_t result;
    int ahead = 0;

    open_game(&p, game, &random);
    while (!game_end(&p, game, &result)) {
        int balance = material(&p);
        ahead = balance >= 5 ? (ahead > 0 ? ahead + 1 : 1) : balance <= -5 ? (ahead < 0 ? ahead - 1 : -1) : 0;
        if (ahead >= 10) return 2;
        if (ahead <= -10) return 0;
        use(set[p.side], &p);
        search_clear();
        search(&p, limits, &found);
        play(&p, game, found.best);
    }
    return result;
}

static bool get(void *to, size_t size) { return fread(to, size, 1, stdin) == 1; }

int main(void)
{
    static Game game;
    static Weights set[2];
    uint64_t seed;
    uint32_t pairs, nodes;

#ifndef CURVE
    for (int n = -ACTIVE; n <= 2 * ACTIVE; n++)     /* as eval_net.c describes it */
        PRODUCT[ACTIVE + n] = (n * n + (2 << NET_SHIFT)) >> (NET_SHIFT + 2);
#endif
    while (get(&seed, sizeof seed)) {
        uint32_t count[3] = { 0 };
        if (!get(&pairs, sizeof pairs) || !get(&nodes, sizeof nodes) || !get(set, sizeof set))
            fail("the input ends early");
        for (uint32_t i = 0; i < pairs; i++)
            for (int swap = 0; swap < 2; swap++) {
                Limits limits = { .nodes = nodes };
                const Weights *players[2] = { &set[swap], &set[!swap] };
                uint8_t result = play_duel(&game, mix(mix(seed) + i), players, &limits);
                count[swap ? result : 2 - result]++;
            }
        fwrite(count, sizeof count, 1, stdout);
        fflush(stdout);
    }
    return 0;
}
