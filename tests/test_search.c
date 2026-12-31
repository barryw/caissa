/* Search tests. Nothing here depends on the evaluation beyond material order.
 *
 * search.c is included, not linked, so that two tests can reach its table and
 * its move bounds. */
#include "eval.h"

/* No evaluation here comes near the clamps of evaluate(), so a test can force a score. */
static int16_t forced_eval;
static int16_t eval_or_forced(const struct Position *p) { return forced_eval ? forced_eval : eval(p); }
#define eval(p) eval_or_forced(p)
#ifdef EVAL_CLASSIC
static int16_t keep_or_forced(struct Position *p) { return forced_eval ? forced_eval : eval_keep(p); }
#define eval_keep(p) keep_or_forced(p)
#endif

#include "../model/search.c"
#include "oracle.h"

static int all_legal(Position *p, Move *out)
{
    Move moves[MAX_MOVES];
    int n = gen_captures(p, moves), legal = 0;

    n += gen_quiets(p, moves + n);
    for (int i = 0; i < n; i++)
        if (move_legal(p, moves[i])) out[legal++] = moves[i];
    return legal;
}

static Move read_move(const char *s)
{
    return move_new((s[1] - '1') << 4 | (s[0] - 'a'), (s[3] - '1') << 4 | (s[2] - 'a'), EMPTY);
}

/* Searches, and checks what holds for every search. */
static Result run(Position *p, Limits limits)
{
    Position before;
    Result r;

    eval_root(p);           /* as search() does: all else must stay */
    before = *p;
    search(p, &limits, &r);
    check_same(p, &before);
    CHECK(p->ply == 0);
    if (limits.nodes) CHECK(r.nodes <= limits.nodes * (limits.uneven ? 2 : 1));
    if (limits.depth) CHECK(r.depth <= limits.depth);
    if (r.best) CHECK(move_pseudo_legal(p, r.best) && move_legal(p, r.best));
    else CHECK(all_legal(p, (Move[MAX_MOVES]){ 0 }) == 0);
    return r;
}

static Result run_fresh(Position *p, Limits limits)
{
    search_clear();
    return run(p, limits);
}

/* ---- mates ---- */

/* Made at random; python-chess enumerated every line: the mate is forced in
 * exactly this many moves, and only this move forces it. */
static const struct { const char *fen; int moves; const char *best; } MATES[] = {
    { "8/8/5pP1/P2R4/B7/8/K2p4/2k1b3 w - - 0 1", 1, "d5c5" },
    { "8/1r6/2k1K3/5n2/8/2q5/2pB1P1N/8 b - - 0 1", 1, "f5g7" },
    { "2K5/8/3R3n/1r1q4/7P/2p5/N7/6k1 b - - 0 1", 2, "d5d6" },
    { "8/3Q4/p6n/3B4/2P1K3/8/1r2k3/6R1 w - - 0 1", 2, "d7g7" },
    { "2b5/k7/3KN3/8/1QP5/3p3P/5p2/8 w - - 0 1", 3, "d6c7" },
    { "7K/Bn6/8/8/4p3/4P3/4Pk2/r1q5 b - - 0 1", 3, "c1c7" },
};

/* Do the features that are on only save work, or can they miss something at this
 * depth that a deeper search finds? */
static bool exact = true;

static void test_mates(void)
{
    for (size_t i = 0; i < sizeof MATES / sizeof *MATES; i++) {
        Position p = from_fen(MATES[i].fen);
        int plies = 2 * MATES[i].moves - 1;
        Result r = run_fresh(&p, (Limits){ .depth = plies });

        /* Features that are not exact may see it later, or first see a slower one,
         * but must never claim a quicker one. */
        for (int depth = plies; !exact && r.score < MATE_FOUND; depth++) {
            CHECK(depth < plies + 4);
            r = run_fresh(&p, (Limits){ .depth = depth });
        }
        CHECK(r.score <= MATE_SCORE - plies);
        if (!exact) continue;

        CHECK(r.best == read_move(MATES[i].best));
        CHECK(r.score == MATE_SCORE - plies && r.depth == plies);

        /* Going deeper, and moving on through the mate with the table still
         * full, keeps the distance right. */
        r = run(&p, (Limits){ .depth = plies + 2 });
        CHECK(r.score == MATE_SCORE - plies);
        while (plies > 0) {
            Move replies[MAX_MOVES];
            pos_commit(&p, r.best);
            plies--;
            r = run(&p, (Limits){ .depth = plies + 1 });
            if (plies == 0) { CHECK(r.best == 0 && r.score == -MATE_SCORE); break; }
            CHECK(r.score == plies - MATE_SCORE);   /* the longest defence */
            CHECK(all_legal(&p, replies) > 0);
            pos_commit(&p, r.best);
            plies--;
            r = run(&p, (Limits){ .depth = plies });
            CHECK(r.score == MATE_SCORE - plies);
        }
    }
}

/* A mate read from the table counts from where the position stands now. Each has
 * one legal move and is mated by the second move after it. A first search stores
 * that; the second is too shallow to see it for itself. */
static void test_mates_from_the_table(void)
{
    static const char *const FENS[] = {
        "5K2/8/3p1qb1/8/1k6/8/8/8 w - - 0 1", "2K1k3/6R1/8/8/8/6N1/8/Q7 b - - 0 1",
    };
    for (size_t i = 0; i < sizeof FENS / sizeof *FENS; i++) {
        Position p = from_fen(FENS[i]);
        CHECK(run_fresh(&p, (Limits){ .depth = 2 }).score > 4 - MATE_SCORE);
        CHECK(run_fresh(&p, (Limits){ .depth = 4 }).score == 4 - MATE_SCORE);
        CHECK(run(&p, (Limits){ .depth = 2 }).score == 4 - MATE_SCORE);
        /* The same with the later position searched first, as a root. */
        Move only = run(&p, (Limits){ .depth = 1 }).best;
        Position next = p;
        pos_commit(&next, only);
        CHECK(run_fresh(&next, (Limits){ .depth = 3 }).score == MATE_SCORE - 3);
        CHECK(run(&p, (Limits){ .depth = 2 }).score == 4 - MATE_SCORE);
    }
}

/* A mate stored deep in the tree can be more than MAX_PLY half-moves from the
 * root that found it, and is still a mate counted from its node. No short game
 * gives such an entry, so it is put in the table by hand. */
static void test_long_mate_in_the_table(void)
{
    Position p = from_fen("5K2/8/3p1qb1/8/1k6/8/8/8 w - - 0 1");     /* one legal move */
    Move only = run_fresh(&p, (Limits){ .depth = 1 }).best;

    search_clear();
    pos_make(&p, only);
    /* Mated 40 half-moves from a root 30 plies above, 10 from here. */
    table_store(p.hash, 30, 1, BOUND_EXACT, 0, 40 - MATE_SCORE);
    pos_unmake(&p);
    CHECK(run(&p, (Limits){ .depth = 2 }).score == MATE_SCORE - 11);
}

static void test_no_legal_moves(void)
{
    Position stalemate = from_fen("7k/5Q2/6K1/8/8/8/8/8 b - - 0 1");
    Position mated = from_fen("R5k1/5ppp/8/8/8/8/8/4K3 b - - 0 1");
    Result r = run_fresh(&stalemate, (Limits){ .depth = 3 });

    CHECK(r.best == 0 && r.score == 0 && r.nodes == 0);
    r = run_fresh(&mated, (Limits){ .nodes = 100 });
    CHECK(r.best == 0 && r.score == -MATE_SCORE && r.nodes == 0);
}

/* ---- limits ---- */

typedef struct { uint32_t calls, stop_at; } Polls;

static bool stop_at(void *ctx)
{
    Polls *polls = ctx;
    return ++polls->calls >= polls->stop_at;
}

static void test_limits(void)
{
    static const uint32_t NODES[] = { 1, 2, 3, 7, 40, 41, 500, 1750 };

    for (int i = 0; i < N_PERFT; i++) {
        Position p = from_fen(PERFT[i].fen);
        for (size_t j = 0; j < sizeof NODES / sizeof *NODES; j++) {
            Result r = run_fresh(&p, (Limits){ .nodes = NODES[j] });
            CHECK(r.best && r.nodes == NODES[j]);

            Polls polls = { 0, NODES[j] };
            r = run_fresh(&p, (Limits){ .stop = stop_at, .ctx = &polls });
            CHECK(r.best);
            CHECK(polls.calls == polls.stop_at);     /* no more calls after a true */
            CHECK(r.nodes == polls.calls - 1);       /* one call before each move */
        }
        Result r = run_fresh(&p, (Limits){ .depth = 2 });
        CHECK(r.depth == 2);
        /* Wherever the limit falls, repeated searches of a move included. */
        for (uint32_t nodes = 1; nodes <= 400; nodes++) {
            r = run_fresh(&p, (Limits){ .nodes = nodes });
            CHECK(r.best && r.nodes == nodes);
        }
    }
}

/* Counts how often the best score at the root rises. */
static int rises;
static int16_t risen_to;
static bool see_rise(void *unused)
{
    (void)unused;
    if (pos->ply == 0 && node.best[0] > risen_to) {
        risen_to = node.best[0];
        rises++;
    }
    return false;
}

/* A root move that beats the best one in a narrow window is searched again, and that
 * is a node too. At depth 1, with nothing to capture, those are all the nodes. */
static void test_repeated_searches_are_nodes(void)
{
    static const char *const FENS[] = {
        "4k3/8/8/8/8/8/PP6/4K3 w - - 0 1", "4k3/1p4pp/8/8/8/8/8/4K3 b - - 0 1",
        "k7/8/8/8/8/8/3P4/K7 w - - 0 1",
    };
    int again = 0;

    for (size_t i = 0; i < sizeof FENS / sizeof *FENS; i++) {
        Position p = from_fen(FENS[i]);
        Move moves[MAX_MOVES];
        rises = 0;
        risen_to = -INFINITE;
        Result r = run_fresh(&p, (Limits){ .depth = 1, .stop = see_rise });
        see_rise(NULL);                 /* after the last move */
        CHECK(r.nodes == (uint32_t)(all_legal(&p, moves) + (pvs ? rises - 1 : 0)));
        again += rises - 1;
    }
    CHECK(again > 0);
}

/* An interrupted iteration counts only from its first root move's end on. */
static void test_interrupted_iteration(void)
{
    Position p = from_fen(PERFT[1].fen);
    Result two = run_fresh(&p, (Limits){ .depth = 2 });
    Result just_after = run_fresh(&p, (Limits){ .nodes = two.nodes + 1 });

    CHECK(just_after.depth == 2);
    CHECK(just_after.best == two.best && just_after.score == two.score);
}

/* The best move so far comes first, so the first score to come out of the next
 * iteration is its score. It may be the score of the iteration before. */
static void test_best_move_goes_first(void)
{
    static const char *const FENS[] = {
        "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1", "4k3/P6p/8/8/2n5/8/1B4p1/4K3 b - - 0 1",
        "4k3/8/8/2n5/8/3P4/5R2/4K3 b - - 0 1", "4k3/2p5/8/3p4/8/2B5/4P3/4K3 w - - 0 1",
    };
    int told_apart = 0;

    for (size_t i = 0; i < sizeof FENS / sizeof *FENS; i++) {
        Position p = from_fen(FENS[i]);
        Result one_move = run_fresh(&p, (Limits){ .nodes = 1 });    /* best is the first in order */
        Result two = run_fresh(&p, (Limits){ .depth = 2 }), r;
        uint32_t nodes = two.nodes;
        do {
            r = run_fresh(&p, (Limits){ .nodes = ++nodes, .depth = 3 });
            CHECK(r.best == two.best || r.depth == 3);
        } while (r.depth == 2 && node.best[0] == -INFINITE);
        told_apart += two.best != one_move.best && r.depth == 2;
    }
    CHECK(told_apart > 0);
}

/* Trees that end before the depth does, and lines of MAX_PLY moves. */
static void test_deep(void)
{
    Position p = from_fen("8/8/8/8/8/k1p5/2P5/K7 w - - 98 90");    /* all lines end by move 100 */
    Result r = run_fresh(&p, (Limits){ 0 });
    CHECK(r.best && r.depth == MAX_PLY && r.nodes < 1000);

    /* Two kings, one shut in on its first rank, can go 32 half-moves without
     * repeating. */
    p = from_fen("k7/8/p1p1p1p1/P1P1P1P1/8/p1p1p1p1/P1P1P1P1/K7 w - - 0 1");
    memset(&node, 0, sizeof node);
    r = run_fresh(&p, (Limits){ 0 });
    CHECK(r.best && r.depth == MAX_PLY);
    CHECK(node.move[MAX_PLY - 1]);      /* some line did */
}

/* ---- draws ---- */

/* Finds a game that starts after m from p and comes back to p, so that playing
 * m now repeats that first position. */
static bool with_history(Position *p, Move m, Position *out)
{
    Move back = move_new(move_to(m), move_from(m), EMPTY), replies[MAX_MOVES];
    Position after = *p;
    char fen[96];
    int n;

    if (p->board[move_to(m)] != EMPTY || PIECE_TYPE(p->board[move_from(m)]) == PAWN) return false;
    pos_commit(&after, m);
    pos_to_fen(&after, fen);
    n = all_legal(&after, replies);
    for (int i = 0; i < n; i++) {
        Move there = replies[i], home = move_new(move_to(there), move_from(there), EMPTY);
        if (after.board[move_to(there)] != EMPTY
            || PIECE_TYPE(after.board[move_from(there)]) == PAWN) continue;
        *out = from_fen(fen);
        pos_commit(out, there);
        if (!move_pseudo_legal(out, back) || !move_legal(out, back)) continue;
        pos_commit(out, back);
        if (!move_pseudo_legal(out, home) || !move_legal(out, home)) continue;
        pos_commit(out, home);
        CHECK(out->hash == p->hash);
        return true;
    }
    return false;
}

static void test_repetition(void)
{
    Position p = from_fen("7k/8/8/8/3Q4/8/8/K7 b - - 0 1"), game;
    Move moves[MAX_MOVES];
    int n = all_legal(&p, moves), tried = 0;

    /* The lost side goes for the repetition, whichever move gives it. */
    for (int i = 0; i < n; i++) {
        if (!with_history(&p, moves[i], &game)) continue;
        Result r = run_fresh(&game, (Limits){ .depth = 3 });
        CHECK(r.best == moves[i] && r.score == 0);
        tried++;
    }
    CHECK(tried > 0);

    /* The winning side plays its best move, unless that repeats. */
    p = from_fen("8/8/8/3k4/8/8/1R6/K7 w - - 0 1");
    for (int depth = 1; depth <= 4; depth++) {
        Result r = run_fresh(&p, (Limits){ .depth = depth });
        CHECK(with_history(&p, r.best, &game));
        Result again = run_fresh(&game, (Limits){ .depth = depth });
        CHECK(again.best != r.best && again.score > 100);     /* a repetition gives 0 */
    }

    /* A root that is itself a repetition is still searched. */
    game = from_fen(START);
    static const char *const SHUFFLE[] = { "g1f3", "g8f6", "f3g1", "f6g8" };
    for (int i = 0; i < 8; i++) pos_commit(&game, read_move(SHUFFLE[i % 4]));
    CHECK(pos_is_repetition(&game));
    CHECK(run_fresh(&game, (Limits){ .depth = 2 }).best);
}

static void test_fifty_moves(void)
{
    Position p = from_fen("4k3/8/8/8/8/8/8/R3K2R w - - 98 90");

    CHECK(run_fresh(&p, (Limits){ .depth = 1 }).score > 600);
    CHECK(run_fresh(&p, (Limits){ .depth = 2 }).score == 0);
    p = from_fen("4k3/8/8/8/8/8/8/R3K2R w - - 99 90");
    CHECK(run_fresh(&p, (Limits){ .depth = 1 }).score == 0);
    /* Taking the knight loses; any other move draws, however far ahead White is. */
    p = from_fen("8/8/8/3k4/4N3/8/8/R3K2R b - - 98 90");
    CHECK(run_fresh(&p, (Limits){ .depth = 2 }).score == 0);
    /* The same where checks, which cost no depth, reach the limit. */
    p = from_fen("3R4/8/3Qr3/3K4/8/8/8/5k2 b - - 96 90");
    CHECK(!check_ext || run_fresh(&p, (Limits){ .depth = 3 }).score == 0);

    /* Mate on the hundredth half-move counts; a mere check does not. */
    p = from_fen("6k1/5ppp/8/8/8/8/8/R3K3 w - - 99 90");
    Result r = run_fresh(&p, (Limits){ .depth = 1 });
    CHECK(r.best == read_move("a1a8") && r.score == MATE_SCORE - 1);
    p = from_fen("6k1/5pp1/8/8/8/8/8/R3K3 w - - 99 90");
    CHECK(run_fresh(&p, (Limits){ .depth = 3 }).score == 0);

    /* The only move gives a check that a capture answers: a draw all the same,
     * whatever the table remembers from when the clock was lower. */
    static const char *const CHECKS[] = {
        "2KQ4/k7/2r5/3r3n/8/7r/6r1/8 w - -", "8/5q2/8/7R/8/7K/8/2R4k b - -",
    };
    for (size_t i = 0; i < sizeof CHECKS / sizeof *CHECKS; i++) {
        char fen[96];
        snprintf(fen, sizeof fen, "%s 99 90", CHECKS[i]);
        p = from_fen(fen);
        CHECK(run_fresh(&p, (Limits){ .depth = 3 }).score == 0);
        snprintf(fen, sizeof fen, "%s 0 90", CHECKS[i]);
        Position early = from_fen(fen);
        CHECK(run_fresh(&early, (Limits){ .depth = 3 }).score != 0);
        CHECK(run(&p, (Limits){ .depth = 2 }).score == 0);
    }

    /* Past the limit the root still moves, and a pawn move starts afresh. */
    p = from_fen("4k3/8/8/8/8/8/4P3/R3K2R w - - 120 90");
    r = run_fresh(&p, (Limits){ .depth = 3 });
    CHECK(PIECE_TYPE(p.board[move_from(r.best)]) == PAWN && r.score > 600);
}

/* ---- the same answer as a plain search ---- */

static struct { long nodes, repetitions, fifty, mates, stalemates, evasions; } seen;
static long minimax_left;       /* nodes; at 0 it gives up and its scores mean nothing */

/* Minimax: no table, no move order, and nothing left out but what see_prune leaves
 * out of quiescence and, to save time, the moves after one that reaches beta: they
 * cannot change the score at the root. Goes deeper after a check if check_ext does. */
static int minimax(Position *p, int depth, int alpha, int beta)
{
    Move moves[MAX_MOVES];
    bool checked = in_check(p), quiet = depth == 0 && !checked;
    int n, best = -MATE_SCORE + p->ply;

    if (minimax_left == 0) return 0;
    pos = p;                /* for evaluate() */
    n = all_legal(p, moves);
    minimax_left--;
    seen.nodes++;
    if (p->ply > 0) {
        if (pos_is_repetition(p)) { seen.repetitions++; return 0; }
        if (p->halfmove >= 100 && !(checked && n == 0)) { seen.fifty++; return 0; }
    }
    if (p->ply == MAX_PLY) return evaluate();
    if (quiet) best = evaluate();
    else if (n == 0) {
        if (checked) { seen.mates++; return best; }
        seen.stalemates++;
        return 0;
    }
    seen.evasions += depth == 0 && checked;
    for (int i = 0; i < n && best < beta; i++) {
        uint8_t type = PIECE_TYPE(p->board[move_from(moves[i])]), to = move_to(moves[i]);
        if (quiet && p->board[to] == EMPTY
            && !(type == PAWN && (to == p->ep || (to >> 4) % 7 == 0))) continue;
        if (quiet && see_prune && exchange_sign(p, moves[i]) < 0) continue;
        pos_make(p, moves[i]);
        int score = -minimax(p, depth - (depth && !(check_ext && in_check(p))), -beta,
                             -(best > alpha ? best : alpha));
        pos_unmake(p);
        if (score > best) best = score;
    }
    return best;
}

/* Empties the table at every node. The search asks before each move it makes,
 * and looks in the table only after making one, so it never finds an entry and
 * the table cannot change the result. */
static bool clear_table(void *unused)
{
    (void)unused;
    search_clear();
    return false;
}

/* False when minimax was too slow to give an answer. */
static bool check_minimax(Position *p, int depth)
{
    minimax_left = 100000;
    eval_root(p);                       /* so that both look at the board alike */
    int want = minimax(p, depth, -INFINITE, INFINITE);
    if (minimax_left == 0) return false;
    Result r = run_fresh(p, (Limits){ .depth = depth, .stop = clear_table });

    if (r.score != want) {
        char fen[96];
        pos_to_fen(p, fen);
        fprintf(stderr, "%s depth %d: search %d, minimax %d\n", fen, depth, r.score, want);
        exit(1);
    }
    CHECK(r.depth == depth || !r.best);
    if (r.best) {
        pos_make(p, r.best);
        minimax_left = 100000;
        CHECK(-minimax(p, depth - !(check_ext && in_check(p)), -INFINITE, INFINITE) == want);
        pos_unmake(p);
    }
    return true;
}

static void test_minimax(void)
{
    static const struct { const char *fen; int depth, games; } FROM[] = {
        { "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1", 3, 15 },
        { "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1", 4, 3 },
        { "4k3/P6p/8/8/2n5/8/1B4p1/4K3 w - - 0 1", 3, 15 },
        { "7k/5Q2/8/6K1/8/8/8/8 w - - 0 1", 4, 10 },
        { "k7/8/2K5/8/8/7p/P7/1R6 w - - 97 60", 4, 10 },
        { "r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1", 2, 10 },
        { START, 2, 5 },
        /* A capture that see_prune leaves out would change the score. */
        { "8/8/3K3B/1k6/p7/1np5/3N4/8 b - - 0 51", 1, 1 },
        { "2r5/6p1/4p3/4Pk1P/5P2/1pK5/8/2B5 w - - 3 48", 1, 1 },
        { "3k4/2p5/5P2/4K2n/8/8/8/8 w - - 1 56", 1, 1 },
        { "R6R/3Q4/1Q4Q1/4Q3/2Q4Q/Q4Q2/pp1Q4/kBNN1KB1 w - - 0 1", 1, 1 },
    };
    uint32_t no_room = search_no_room;
    int compared = 0, too_slow = 0;

    for (size_t i = 0; i < sizeof MATES / sizeof *MATES; i++) {
        Position p = from_fen(MATES[i].fen);
        for (int depth = 1; depth <= 3; depth++)
            check_minimax(&p, depth) ? compared++ : too_slow++;
    }
    for (size_t i = 0; i < sizeof FROM / sizeof *FROM; i++)
        for (int game = 0; game < FROM[i].games; game++) {
            Position p = from_fen(FROM[i].fen);
            Move moves[MAX_MOVES];
            for (int move = 0; move < 12; move++) {
                int n = all_legal(&p, moves);
                if (move % 4 == 0)
                    for (int depth = 1; depth <= FROM[i].depth; depth++)
                        check_minimax(&p, depth) ? compared++ : too_slow++;
                if (n == 0) break;
                pos_commit(&p, moves[rnd(n)]);
            }
        }
    printf("minimax: %d searches agree, %d too slow to compare; %ld nodes, %ld repetitions, %ld fifty-move draws, %ld mates, "
           "%ld stalemates, %ld evasions at the horizon\n", compared, too_slow, seen.nodes, seen.repetitions,
           seen.fifty, seen.mates, seen.stalemates, seen.evasions);
    CHECK(compared > 400);
    CHECK(seen.repetitions && seen.fifty && seen.mates && seen.stalemates && seen.evasions);
    CHECK(search_no_room == no_room);       /* or the two would differ */
}

/* Without qtable the table changes nothing either, up to depth 3 and far from move 50. A node
 * that asks it is then one or two moves from the root, so by the side to move an
 * entry of enough depth comes from the same ply, and stands for the same
 * subtree. Moving on to a later position keeps that true one depth lower, and
 * meets bounds that were found with a narrower window. */
static void test_table_keeps_the_score(void)
{
    int positions = 0, views_changed = 0;

    for (int game = 0; positions < 700; game++) {
        Position p = from_fen(PERFT[game % N_PERFT].fen);
        Move moves[MAX_MOVES];
        for (int move = 0, n; move < 60 && (n = all_legal(&p, moves)); move++) {
            pos_commit(&p, moves[rnd(n)]);
            n = all_legal(&p, moves);
            if (!n || move % 6 || p.halfmove > 90) continue;
            Result plain = run_fresh(&p, (Limits){ .depth = 3, .nodes = 20000, .stop = clear_table });
            if (plain.depth < 3) continue;
            CHECK(run_fresh(&p, (Limits){ .depth = 3 }).score == plain.score);

            Position next = p, seen_anew;
            pos_commit(&next, moves[rnd(n)]);
            /* Where an evaluation chooses another view of the board now, the table has scores of the old. */
            seen_anew = next;
            eval_root(&seen_anew);
            if (memcmp(&seen_anew.eval, &next.eval, sizeof next.eval)) {
                views_changed++;
                continue;
            }
            int score = run(&next, (Limits){ .depth = 2 }).score;
            CHECK(score == run_fresh(&next, (Limits){ .depth = 2, .stop = clear_table }).score);
            positions++;
        }
    }
    CHECK(views_changed < 70);
}

/* With check_ext a position can come up with more or less depth left, depending on
 * the checks before it, so the table now and then knows more than was asked, and a few
 * scores may differ: without qtable only at depth 3. In 36,000 scores it is one in 300 or so, that is 1.6 of these. */
static void test_table_with_checks(void)
{
    enum { N = 250 };
    int positions = 0, differ = 0;

    CHECK(check_ext);
    for (int game = 0; positions < N; game++) {
        Position p = from_fen(PERFT[game % N_PERFT].fen);
        Move moves[MAX_MOVES];
        for (int move = 0, n; move < 60 && (n = all_legal(&p, moves)); move++) {
            pos_commit(&p, moves[rnd(n)]);
            if (!all_legal(&p, moves) || move % 6 || p.halfmove > 60) continue;
            for (uint8_t depth = 2; depth <= 3; depth++) {
                Result plain = run_fresh(&p, (Limits){ .depth = depth, .nodes = 20000,
                                                       .stop = clear_table });
                if (plain.depth < depth) break;
                bool same = run_fresh(&p, (Limits){ .depth = depth }).score == plain.score;
                CHECK(same || depth == 3 || qtable);
                differ += !same;
                positions += depth == 3;
            }
        }
    }
    printf("table with checks: %d of %d scores differ\n", differ, 2 * positions);
    CHECK(differ <= N / 50);
}

/* ---- storage and state ---- */

/* What is stored is found again, until two positions sharing its pair replace it.
 * With no table nothing is found. */
static void test_table_size(void)
{
    static const uint32_t HASHES[] = { 1, 0x12345678, 0xFFFFFFFF };
    uint8_t lock[3];
    bool found;

    if (TT_ENTRIES == 1536) return;         /* test_three_places */
    for (size_t i = 0; i < sizeof HASHES / sizeof *HASHES; i++) {
        uint32_t hash = HASHES[i];
        search_clear();
        table_store(hash, 0, 1, BOUND_EXACT, 0, 5);
        table_entry(hash, lock, &found);
        CHECK(found == (TT_ENTRIES > 0));
        if (!TT_ENTRIES) continue;
        table_store(hash ^ TT_ENTRIES / 2, 0, 9, BOUND_EXACT, 0, 5);
        table_store(hash ^ TT_ENTRIES / 2 ^ 1, 0, 9, BOUND_EXACT, 0, 5);
        table_store(hash ^ TT_ENTRIES, 0, 9, BOUND_EXACT, 0, 5);        /* the other of the pair */
        table_entry(hash, lock, &found);
        CHECK(found);
        table_store(hash ^ TT_ENTRIES * 2, 0, 9, BOUND_EXACT, 0, 5);
        table_entry(hash, lock, &found);
        CHECK(!found);
    }
}

/* The score stored for a hash, 0 for none. */
static int16_t stored(uint32_t hash)
{
    uint8_t lock[3];
    bool found;
    const TableEntry *e = table_entry(hash, lock, &found);

    return found ? e->score : 0;
}

/* The entry of a pair that is worth less gives way: an empty one, one of an earlier search,
 * or the shallower. A deeper entry of the same search stays when quiescence, or the same
 * position, comes with less depth. */
static void test_replacement(void)
{
    const uint32_t here = 0x12345678, other = here ^ 0x10000000, third = here ^ 0x20000001;

    if (!TT_ENTRIES || TT_ENTRIES == 1536) return;
    search_clear();
    table_store(here, 0, 3, BOUND_EXACT, 0, 1);
    table_store(here, 0, 2, BOUND_EXACT, 0, 2);
    CHECK(stored(here) == 1);
    table_store(here, 0, 3, BOUND_EXACT, 0, 3);
    CHECK(stored(here) == 3);
    table_store(other, 0, 2, BOUND_EXACT, 0, 4);
    CHECK(stored(here) == 3 && stored(other) == 4);
    table_store(third, 0, 0, BOUND_EXACT, 0, 5);
    CHECK(stored(here) == 3 && stored(other) == 4 && stored(third) == 0);
    table_store(third, 0, 1, BOUND_EXACT, 0, 5);
    CHECK(stored(here) == 3 && stored(other) == 0 && stored(third) == 5);
    search_bit ^= THIS_SEARCH;
    table_store(other, 0, 0, BOUND_EXACT, 0, 6);
    CHECK(stored(here) == 3 && stored(other) == 6 && stored(third) == 0);
    table_store(third, 0, 0, BOUND_EXACT, 0, 7);
    CHECK(stored(here) == 0 && stored(other) == 6 && stored(third) == 7);
    table_store(here, 0, MAX_PLY, BOUND_LOWER, 0, 8);       /* more depth than an entry holds */
    CHECK(stored(here) == 8);
    search_clear();
}

/* With 1,536 entries the lowest 9 bits of a hash choose a set of three, in which a position may be at any of the places.
 * The least worth gives way, and of equals the one that bit 9 names, else the first. */
static void test_three_places(void)
{
    const uint32_t set = 0x12345478, a = set, b = set ^ 0x10000000, c = set ^ 0x20000000, d = set ^ 0x30000000;

    if (TT_ENTRIES != 1536) return;
    search_clear();
    for (int bit = 0; bit < 9; bit++) table_store(set ^ 1u << bit, 0, 9, BOUND_EXACT, 0, 9);    /* other sets */
    table_store(a, 0, 3, BOUND_EXACT, 0, 1);
    table_store(b, 0, 2, BOUND_EXACT, 0, 2);
    table_store(c, 0, 4, BOUND_EXACT, 0, 3);
    CHECK(stored(a) == 1 && stored(b) == 2 && stored(c) == 3);
    for (int bit = 0; bit < 9; bit++) CHECK(stored(set ^ 1u << bit) == 9);
    for (int bit = 9; bit < 32; bit++) CHECK(!stored(a ^ 1u << bit) || (a ^ 1u << bit) == b || (a ^ 1u << bit) == c);
    table_store(d, 0, 0, BOUND_EXACT, 0, 4);                /* quiescence takes nothing deeper of this search */
    CHECK(stored(a) == 1 && stored(b) == 2 && stored(c) == 3 && !stored(d));
    table_store(d, 0, 1, BOUND_EXACT, 0, 4);
    CHECK(stored(a) == 1 && !stored(b) && stored(c) == 3 && stored(d) == 4);
    table_store(c, 0, 3, BOUND_EXACT, 0, 5);                /* the same position with less depth */
    CHECK(stored(c) == 3);
    search_bit ^= THIS_SEARCH;
    table_store(c, 0, 0, BOUND_EXACT, 0, 6);
    CHECK(stored(a) == 1 && stored(c) == 6 && stored(d) == 4);

    for (int own = 0; own < 2; own++) {                     /* all worth the same */
        const uint32_t next = d ^ (uint32_t)own << 9;
        search_clear();
        for (int i = 0; i < 3; i++) table_store(set ^ (uint32_t)i << 28, 0, 5, BOUND_EXACT, 0, i + 1);
        table_store(next, 0, 5, BOUND_EXACT, 0, 4);
        for (int i = 0; i < 3; i++) CHECK(stored(set ^ (uint32_t)i << 28) == (i == own ? 0 : i + 1));
        CHECK(stored(next) == 4);
    }
    search_clear();
}

/* Quiescence takes a score from the table, and of its moves only captures. */
static void test_qtable(void)
{
    Position p = from_fen("k7/8/8/3p4/4P3/8/8/K7 w - - 0 1");
    Move moves[2] = { read_move("e4d5"), read_move("e4e5") };
    int16_t score;

    if (!TT_ENTRIES) return;
    pos = &p;
    pos_make_null(&p);
    p.side ^= 1;
    node.end[0] = 0;
    for (int quiet = 0; quiet < 2; quiet++) {
        search_clear();
        table_store(p.hash, 1, 0, BOUND_LOWER, moves[quiet], 100);
        bool known = open_node(0, false, 98, 99, &score);
        CHECK(!qtable || (known && score == 100));
        CHECK(!open_node(0, false, 5000, 5001, &score));
        CHECK(node.hash_move[1] == (qtable && !quiet ? moves[0] : 0));
    }
    search_clear();
}

/* Crowds of queens fill the shared move storage. The sanitizer build catches a
 * write past its end. */
static void test_move_storage(void)
{
    static const char *const FENS[] = {
        "R6R/3Q4/1Q4Q1/4Q3/2Q4Q/Q4Q2/pp1Q4/kBNN1KB1 w - - 0 1",
        "3k4/q1q1q1q1/1q1q1q1q/q7/7Q/Q1Q1Q1Q1/1Q1Q1Q1Q/3K4 w - - 0 1",
    };
    for (size_t i = 0; i < sizeof FENS / sizeof *FENS; i++) {
        Position p = from_fen(FENS[i]);
        uint32_t before = search_no_room;
        for (uint32_t nodes = 1; nodes < 1000000; nodes *= 9)
            CHECK(run_fresh(&p, (Limits){ .nodes = nodes }).best);
        printf("crowd %zu: %u nodes without room\n", i + 1, (unsigned)(search_no_room - before));
    }
    CHECK(search_no_room > 0);
}

/* Counts the generated moves of each piece against the bound has_room gives it. */
static void check_move_bounds(Position *p, int *most_seventh)
{
    Move moves[MAX_MOVES];
    int n = gen_captures(p, moves), count[128] = { 0 };

    n += gen_quiets(p, moves + n);
    for (int i = 0; i < n; i++) count[move_from(moves[i])]++;
    pos = p;
    for (int sq = 0; sq < 128; sq++) {
        if (!count[sq]) continue;
        CHECK(count[sq] <= most_moves(sq, PIECE_TYPE(p->board[sq])));
        if (PIECE_TYPE(p->board[sq]) == PAWN && sq >> 4 == (p->side == WHITE ? 6 : 1)
            && count[sq] > *most_seventh)
            *most_seventh = count[sq];
    }
}

static void test_move_bounds(void)
{
    static const char *const FENS[] = {     /* a pawn with two captures and a push */
        "1r1rk3/2P5/8/8/8/8/8/4K3 w - - 0 1", "4k3/8/8/8/8/8/2p5/1R1RK3 b - - 0 1",
    };
    for (size_t i = 0; i < sizeof FENS / sizeof *FENS; i++) {
        Position p = from_fen(FENS[i]);
        int most = 0;
        check_move_bounds(&p, &most);
        CHECK(most == 12);
    }
    for (int game = 0; game < 300; game++) {
        Position p = from_fen(PERFT[game % N_PERFT].fen);
        Move moves[MAX_MOVES];
        int most = 0;
        for (int move = 0, n; move < 80 && (n = all_legal(&p, moves)); move++) {
            check_move_bounds(&p, &most);
            pos_commit(&p, moves[rnd(n)]);
        }
    }
}

static bool same_result(Result a, Result b)
{
    return a.best == b.best && a.score == b.score && a.nodes == b.nodes && a.depth == b.depth;
}

static void test_reproducible(void)
{
    Result first[N_PERFT];

    for (int pass = 0; pass < 2; pass++) {
        search_clear();
        for (int i = 0; i < N_PERFT; i++) {     /* the table carries over within a pass */
            Position p = from_fen(PERFT[i].fen);
            run(&p, (Limits){ .nodes = 1750 });
            Result r = run(&p, (Limits){ .depth = 4, .nodes = 50000 });    /* nodes tell more */
            if (pass) CHECK(same_result(r, first[i]));
            first[i] = r;
        }
    }
    Position p = from_fen(PERFT[1].fen);
    Result fresh = run_fresh(&p, (Limits){ .depth = 3 });
    Result warm = run(&p, (Limits){ .depth = 3 });
    if (TT_ENTRIES) CHECK(warm.nodes < fresh.nodes);    /* the table does something */
}

/* ---- bare kings ---- */

static int evaluate_fen(const char *fen)
{
    Position p = from_fen(fen);
    pos = &p;
    return evaluate();
}

/* The evaluation of fen, which must be the same with the colours swapped. */
static int evaluate_both(const char *fen)
{
    char mirrored[96];
    int score = evaluate_fen(fen);

    mirror_fen(fen, mirrored);
    CHECK(evaluate_fen(mirrored) == score);
    CHECK(abs(score) <= 10000);
    return score;
}

static void test_bare_king(void)
{
    static const char *const DRAWN[] = {
        "4k3/8/8/8/8/8/8/K7 w - - 0 1", "4k3/8/8/8/8/8/8/KN6 w - - 0 1",
        "4k3/8/8/8/8/8/8/KB6 b - - 0 1", "4k3/8/8/8/8/8/8/KNN5 w - - 0 1",
        "4k3/8/8/8/8/8/1B6/K1B5 w - - 0 1",         /* both on dark squares */
        "K7/8/8/8/8/8/8/4k1nn b - - 0 1",
    };
    static const char *const WON[] = {      /* seen by the side with the pieces */
        "4k3/8/8/8/8/8/8/KQ6 w - - 0 1", "4k3/8/8/8/8/8/8/KR6 w - - 0 1",
        "4k3/8/8/8/8/8/8/KBB5 w - - 0 1", "4k3/8/8/8/8/8/8/KBN5 w - - 0 1",
        "4k3/8/8/8/8/8/8/KNNN4 w - - 0 1", "k7/8/8/3K4/8/8/8/qr6 b - - 0 1",
    };
    for (size_t i = 0; i < sizeof DRAWN / sizeof *DRAWN; i++) CHECK(evaluate_both(DRAWN[i]) == 0);
    for (size_t i = 0; i < sizeof WON / sizeof *WON; i++) CHECK(evaluate_both(WON[i]) > 300);
    CHECK(evaluate_both("4k3/8/8/8/8/8/8/KQ6 b - - 0 1") < -300);

    /* 64 a step from the centre, 32 a step between the kings, on top of eval(). */
    CHECK(drive(0x22, 0x44) == 10 * 32 && drive(0x55, 0x77) == 6 * 64 + 10 * 32);
    CHECK(drive(0x57, 0x77) == DRIVE_MOST);
    Position p = from_fen("7k/8/7K/8/8/8/8/Q7 b - - 0 1");
    pos = &p;
    CHECK(evaluate() == eval(&p) - DRIVE_MOST);
    p.side = WHITE;
    CHECK(evaluate() == eval(&p) + DRIVE_MOST);
    p = from_fen("4k3/8/8/8/8/8/QQQQQRBN/QQQQKBNR b - - 0 1");      /* the most there can be */
    CHECK(evaluate() >= -10000);
    p.side = WHITE;
    CHECK(evaluate() <= 10000);

    /* The clamps: the sum stays within 10,000 whatever eval() says. */
    p = from_fen("7k/8/7K/8/8/8/8/Q7 b - - 0 1");
    forced_eval = -10000;
    CHECK(evaluate() == -10000);
    p.side = WHITE;
    forced_eval = 10000;
    CHECK(evaluate() == 10000);
    forced_eval = 0;

    /* Nothing changes as long as both sides have more than a king, and everything is
     * the same for both colours. */
    for (int game = 0; game < 200; game++) {
        p = from_fen(PERFT[game % N_PERFT].fen);
        Move moves[MAX_MOVES];
        for (int move = 0, n; move < 150 && (n = all_legal(&p, moves)); move++) {
            char fen[96];
            pos_commit(&p, moves[rnd(n)]);
            pos_to_fen(&p, fen);
            int score = evaluate_both(fen);
            eval_root(&p);                      /* as for a position that is set up */
            if (p.others[WHITE] && p.others[BLACK]) CHECK(score == eval(&p));
        }
    }
}

/* Queen or rook, and two bishops, win against themselves before the 50 moves are up. */
static void test_bare_king_is_mated(void)
{
    static const char *const FENS[] = {
        "7k/8/8/8/8/8/8/K2Q4 w - - 0 1", "8/4k3/8/8/8/1K6/8/6Q1 w - - 0 1",
        "8/8/6K1/8/7r/3k4/8/8 b - - 0 1", "8/2k3r1/8/7K/8/8/8/8 b - - 0 1",
        "8/8/8/8/3K1k2/8/8/6BB w - - 0 1",
    };
    for (size_t i = 0; i < sizeof FENS / sizeof *FENS; i++) {
        Position p = from_fen(FENS[i]);
        Move moves[MAX_MOVES];
        search_clear();
        while (all_legal(&p, moves)) {
            CHECK(p.halfmove < 100);
            pos_commit(&p, run(&p, (Limits){ .nodes = 1750 }).best);
        }
        CHECK(in_check(&p));
    }
}

/* ---- features ---- */

static const struct {
    const char *name;
    bool on;                /* by default */
    bool exact;             /* gives the score of minimax() above */
} FEATURES[] = {
    { "see_prune", true, true }, { "delta", true, false }, { "qtable", true, true },
    { "pvs", true, true }, { "aspiration", true, true }, { "nullmove", true, false },
    { "killers", true, true }, { "history", true, true }, { "check_ext", true, true },
    { "rfp", true, false }, { "futility", true, false }, { "lmr", true, false },
#ifdef EVAL_CLASSIC
    { "lazy", true, false },
#endif
};
#define N_FEATURES (sizeof FEATURES / sizeof *FEATURES)

static void test_options(void)
{
    CHECK(sizeof OPTIONS / sizeof *OPTIONS == N_FEATURES);
    for (size_t i = 0; i < N_FEATURES; i++) {
        CHECK(!strcmp(OPTIONS[i].name, FEATURES[i].name) && *OPTIONS[i].value == FEATURES[i].on);
        CHECK(search_set_option(FEATURES[i].name, !FEATURES[i].on));
        CHECK(*OPTIONS[i].value == !FEATURES[i].on);
        search_set_option(FEATURES[i].name, FEATURES[i].on);
    }
    CHECK(!search_set_option("no such feature", 1));
    CHECK(!search_set_option("", 0));
    CHECK(!search_set_option("pvs", 256) && !search_set_option("pvs", -1) && pvs == 1);
}

/* Quiescence leaves out losing captures, but not when they are the only way out of
 * check: that would be a false mate. Here the queen must take a protected rook. */
static void test_see_prune(void)
{
    Position p = from_fen("3q2k1/5ppp/8/1B6/8/8/8/K3R3 w - - 0 1");
    Move check = read_move("e1e8");

    pos_make(&p, check);
    CHECK(exchange_sign(&p, read_move("d8e8")) < 0);
    pos_unmake(&p);
    CHECK(run_fresh(&p, (Limits){ .depth = 1 }).score < MATE_FOUND);
    pos_commit(&p, check);
    CHECK(run_fresh(&p, (Limits){ .depth = 1 }).best == read_move("d8e8"));
}

/* Opens a quiescence node after a pass from fen and counts the moves it tries. What it
 * then has as its best score goes to *best. */
static int quiescence_moves(const char *fen, bool checked, int alpha, int16_t *best)
{
    Position p = from_fen(fen);
    int tried = 0;

    search_clear();
    pos = &p;
    pos_make_null(&p);
    p.side ^= 1;                        /* the same side moves, away from the root */
    node.end[0] = 0;
    CHECK(in_check(&p) == checked);
    CHECK(!open_node(0, checked, alpha, alpha + 1, best));
    while (next_move()) tried++;
    *best = node.best[1];
    return tried;
}

/* Taking the last piece besides the king can be worth more than the piece: what is left
 * may be a draw, as here once both pawns are gone. */
static void test_delta_and_the_last_piece(void)
{
    Position p = from_fen("8/8/5K1p/8/6kP/8/8/8 w - - 0 1");

    for (uint8_t depth = 1; depth <= 2; depth++)
        CHECK(run_fresh(&p, (Limits){ .depth = depth }).score == 0);
}

/* Quiescence leaves out a capture that cannot reach alpha, and all that win less. The
 * score is then above the evaluation but no better than alpha. Promotions, queens and
 * the ways out of check are always tried. */
static void test_delta(void)
{
    static const char TWO[] = "k2r4/8/8/3p3n/4P1P1/8/8/K7 w - - 0 1";      /* pawn or knight */
    Position p = from_fen(TWO);
    int16_t best;
    int now;

#ifdef EVAL_CLASSIC
    uint8_t as_it_was = lazy;
    lazy = 0;               /* the scores here are exact */
#endif
    pos = &p;
    now = evaluate();
    CHECK(quiescence_moves(TWO, false, now + 50, &best) == 2 && best == now);
    CHECK(quiescence_moves(TWO, false, now + 300, &best) == (delta ? 1 : 2));
    CHECK(best == (delta ? now + DELTA[PAWN] : now));
    CHECK(quiescence_moves(TWO, false, now + 2000, &best) == (delta ? 0 : 2));
    CHECK(best == (delta ? now + DELTA[KNIGHT] : now));

    CHECK(quiescence_moves("k7/6P1/8/8/8/8/8/K7 w - - 0 1", false, 9000, &best) >= 1);
    CHECK(quiescence_moves("k7/8/8/3q4/4P3/8/8/K7 w - - 0 1", false, 9000, &best) == 1);
    CHECK(quiescence_moves("k7/8/8/8/8/1n6/P7/K7 w - - 0 1", true, 9000, &best) > 1);
#ifdef EVAL_CLASSIC
    lazy = as_it_was;
#endif
}

#ifdef EVAL_CLASSIC
/* evaluate_near: the evaluation itself in a window that is open, and where the estimate says too little; else an
 * estimate that is nearly always on the same side of beta, and of the scores that open_node compares. */
static void test_near(void)
{
    int skipped = 0, wrong = 0, asked = 0;

    for (int game = 0; game < 300; game++) {
        Position p = from_fen(PERFT[game % N_PERFT].fen);

        pos = &p;
        for (int ply = 0; ply < 12; ply++) {
            Move moves[MAX_MOVES];
            uint8_t depth = rnd(6);
            int n, full, near;
            int16_t beta;

            full = evaluate();
            beta = full + (int)rnd(1200) - 600;
            CHECK(evaluate_near(depth, beta - 2, beta) == full);
            if (ply) p.rest[ply] = p.rest[ply - 1];
            near = evaluate_near(depth, beta - 1, beta);
            asked++;
            if (near != full) {
                const int MARGINS[2][6] = { { 0, MARGIN[1], 0, 0, 0, 0 }, { 0, -MARGIN[1], MARGIN[2], MARGIN[3], 0, 0 } };
                skipped++;
                CHECK(lazy && abs(near - beta) >= 60 - 1);
                for (int i = 0; i < 2; i++)
                    if ((near >= beta + MARGINS[i][depth]) != (full >= beta + MARGINS[i][depth])) {
                        wrong++;
                        break;
                    }
            }
            if (!(n = all_legal(&p, moves))) break;
            pos_make(&p, moves[rnd(n)]);
        }
    }
    printf("evaluations: %d, estimated %d, on the wrong side %d\n", asked, skipped, wrong);
    CHECK(lazy ? skipped > asked / 4 && wrong * 10 < skipped : !skipped);
}
#endif

/* A move that is any pattern of bits, or one of these moves. */
static Move any_move(const Move *moves, int n)
{
    return rnd(4) ? moves[rnd(n)] : (Move)(rnd(256) << 8 | rnd(256));
}

/* A node tries every legal move once, whatever moves other positions left it to
 * try first. */
static void test_every_move_once(void)
{
    for (int game = 0; game < 60; game++) {
        Position p = from_fen(PERFT[game % N_PERFT].fen);
        Move before[MAX_MOVES], legal[MAX_MOVES];
        int n_before = all_legal(&p, before), n;

        for (int move = 0; move < 60 && (n = all_legal(&p, legal)); move++) {
            int16_t score;
            int tried = 0;
            search_clear();
            pos = &p;
            memset(&result, 0, sizeof result);
            result.best = rnd(2) ? any_move(legal, n) : any_move(before, n_before);
            node.killer[0][0] = rnd(2) ? any_move(legal, n) : any_move(before, n_before);
            node.killer[1][0] = rnd(2) ? any_move(legal, n) : any_move(before, n_before);
            if (node.killer[0][0] == node.killer[1][0]) node.killer[1][0] = 0;
            for (int i = 0; i < 20; i++) refuted[rnd(6)][rnd(128)] = rnd(256);
            CHECK(!open_node(2, in_check(&p), -INFINITE, INFINITE, &score));
            for (Move m; (m = next_move()); tried++) {
                int i = 0;
                if (rnd(4) == 0) refuted[rnd(6)][rnd(128)] = rnd(256);  /* as a child might */
                while (i < n && legal[i] != m) i++;
                CHECK(i < n);
                legal[i] = 0;               /* a second time would not be found */
            }
            CHECK(tried == n);
            n_before = all_legal(&p, before);
            pos_commit(&p, before[rnd(n_before)]);
        }
    }
}

/* The counts are bytes: they must not wrap, and must not lose their order. */
static void test_history(void)
{
    Position p = from_fen(START);
    Move often = read_move("g1f3"), once = read_move("b1c3");

    search_clear();
    add_history(&p, once, 1);
    CHECK(*refuted_by(&p, once) == 1 && *refuted_by(&p, often) == 0);
    for (int i = 0; i < 1000; i++) {
        uint8_t before = *refuted_by(&p, often);
        add_history(&p, often, 1 + rnd(MAX_PLY));
        CHECK(*refuted_by(&p, often) > (before >> 1));
        CHECK(*refuted_by(&p, often) > *refuted_by(&p, once) || i == 0);
    }
    CHECK(*refuted_by(&p, often) > 100 && *refuted_by(&p, once) == 0);
    search_clear();
    CHECK(*refuted_by(&p, often) == 0);
}

/* Does a search of p to this depth pass anywhere? The stop callback looks, as it
 * runs before every move is made. */
static bool passed;
static bool see_pass(void *unused)
{
    (void)unused;
    for (uint8_t ply = 0; ply < pos->ply; ply++)
        if (node.move[ply] == 0) {
            passed = true;
            CHECK(ply > 0);                             /* the root must choose a move */
            CHECK(ply + 1 == pos->ply || node.move[ply + 1]);       /* not twice in a row */
            CHECK(!node.checked[ply]);
        }
    return false;
}

static bool passes(const char *fen, uint8_t depth)
{
    Position p = from_fen(fen);

    passed = false;
    run_fresh(&p, (Limits){ .depth = depth, .stop = see_pass });
    return passed;
}

/* Follows the last pass. When its node ends before any move was made there, the pass
 * ended it: with beta, not with the score of the pass, which no move has earned. An entry of the
 * position with more depth stays instead: see test_replacement. */
static struct { uint8_t ply; uint32_t hash; int16_t beta; } last_pass;
static int ended_by_pass;
static bool see_pass_score(void *unused)
{
    uint8_t ply = pos->ply;

    (void)unused;
    if (ply && !node.move[ply - 1]) {
        last_pass.ply = ply - 1;
        last_pass.hash = pos->history[pos->game_history + ply - 1];
        last_pass.beta = node.beta[ply - 1];
    } else if (last_pass.ply && ply <= last_pass.ply) {
        uint8_t lock[3];
        bool found;
        const TableEntry *e = table_entry(last_pass.hash, lock, &found);
        /* A mate is stored with another distance. */
        if (ply < last_pass.ply && found && abs(last_pass.beta) < MATE_FOUND
            && (e->bound_depth & BOUND_DEPTH) <= node.depth[last_pass.ply]) {
            CHECK((e->bound_depth & BOUND_EXACT) == BOUND_LOWER && e->score == last_pass.beta);
            ended_by_pass++;
        }
        last_pass.ply = 0;
    }
    return false;
}

static void test_nullmove(void)
{
    /* Twice in a row hardly ever comes up, so the rule is asked directly. */
    Position p = from_fen(START);
    pos = &p;
    pos_make_null(&p);
    node.move[0] = 0;
    CHECK(!may_pass(4, 0, 100));
    node.move[0] = 1;
    CHECK(may_pass(4, 0, 100) == nullmove);
    CHECK(!may_pass(4, 100, 0));

    /* Never with only pawns: having to move may be what loses. */
    CHECK(passes("r3k3/1p3p2/8/8/8/8/1P3P2/3RK2R w - - 0 1", 7) == nullmove);
    CHECK(!passes("4k3/pppp4/8/8/8/8/4PPPP/4K3 w - - 0 1", 6));

    ended_by_pass = 0;
    for (int i = 0; i < N_PERFT; i++) {
        p = from_fen(PERFT[i].fen);
        last_pass.ply = 0;
        run_fresh(&p, (Limits){ .nodes = 20000, .stop = see_pass_score });
    }
    CHECK((ended_by_pass > 0) == nullmove);
}

/* Depth 2 sees a mate by two quiet checks, a mate at depth 3, only if checks are
 * free. Sides that can check for ever do not make a search endless. */
static void test_check_ext(void)
{
    Position p = from_fen("8/7k/R7/8/8/8/8/1R4K1 w - - 0 1");
    CHECK((run_fresh(&p, (Limits){ .depth = 2 }).score == MATE_SCORE - 3) == check_ext);
    p = from_fen("k7/8/8/3q4/8/8/8/K2Q4 w - - 0 1");
    CHECK(run_fresh(&p, (Limits){ .depth = 5 }).depth == 5);
}

/* A side far ahead is not searched near the leaves, but the root is, and so is a
 * side in check, which may be mated. */
static void test_rfp(void)
{
    Position p = from_fen("7k/8/8/8/8/8/8/K2QR3 b - - 0 1");
    int16_t score = 0;

    search_clear();
    pos = &p;
    memset(&result, 0, sizeof result);
    CHECK(!open_node(1, false, 0, 1, &score));          /* behind */
    pos_make(&p, read_move("h8h7"));
    node.move[0] = 1;
    for (uint8_t depth = 1; depth <= 4; depth++) {
        CHECK(open_node(depth, false, 0, 1, &score) == (rfp && depth <= 3));
        CHECK(!open_node(depth, false, 9999, 10000, &score));
        CHECK(!open_node(depth, true, 0, 1, &score));
    }
    CHECK(open_node(1, false, 0, 1, &score) == rfp && (!rfp || (score > 0 && score < MATE_FOUND)));
    pos_unmake(&p);
    p = from_fen("7k/8/8/8/8/8/8/K2QR3 w - - 0 1");
    CHECK(!open_node(1, false, 0, 1, &score));          /* the root */
}

/* Ends a futile node with killer as its first killer, once its captures, which have no
 * score here, are through. Gives the score and counts the moves tried. */
static int16_t futile_score(const char *fen, Move killer, int *tried)
{
    Position p = from_fen(fen);
    int16_t score;

    search_clear();
    pos = &p;
    pos_make_null(&p);                  /* the same side moves, away from the root */
    p.side ^= 1;
    node.end[0] = 0;
    node.move[0] = 1;
    memset(node.killer, 0, sizeof node.killer);
    node.killer[0][1] = killer;
    CHECK(!open_node(1, false, 10, 11, &score));
    CHECK(node.futile[1]);
    *tried = 0;
    while (next_move()) ++*tried;
    return close_node();
}

/* A side far behind near the leaves leaves out its quiet moves, but that is neither
 * stalemate nor mate. */
static void test_futility(void)
{
    static const struct { const char *fen; int alpha, beta; bool futile; } NODES[] = {
        { "7k/8/8/8/8/8/8/K2QR3 b - - 0 1", 0, 1, true },
        { "7k/8/8/8/8/8/8/K2QR3 b - - 0 1", -5000, 5000, false },
        { "7k/8/8/8/8/8/8/K2QR3 b - - 99 90", 0, 1, false },
        { "7k/8/8/8/8/8/8/K2QR3 w - - 0 1", 9000, 9001, false },     /* it may mate */
    };
    for (size_t i = 0; i < sizeof NODES / sizeof *NODES; i++) {
        Position p = from_fen(NODES[i].fen);
        int16_t score;
        search_clear();
        pos = &p;
        pos_make_null(&p);                      /* to be away from the root */
        p.side ^= 1;
        node.end[0] = 0;
        node.move[0] = 1;
        CHECK(!open_node(1, false, NODES[i].alpha, NODES[i].beta, &score));
        CHECK(node.futile[1] == (futility && NODES[i].futile));
    }

    /* After the bishop takes the rook Black is far behind, but not stalemated. */
    Position p = from_fen("8/8/2K5/q7/3r4/2k1B3/7P/8 w - - 0 1");
    CHECK(run_fresh(&p, (Limits){ .depth = 2 }).best == read_move("e3d4"));
    /* Mate by two quiet checks. The second is left out with the other quiet moves at depth
     * 1 and 2; from depth 3 it is found. */
    p = from_fen("7k/2K5/7P/Q7/q7/8/3r4/8 w - - 0 1");
    CHECK((run_fresh(&p, (Limits){ .depth = 3 }).score == MATE_SCORE - 3) == !futility);
    CHECK(run_fresh(&p, (Limits){ .depth = 5 }).score == MATE_SCORE - 3);

    if (futility) {
        int tried;
        /* No quiet move is tried, but the score is alpha: there is one, be it a killer. */
        CHECK(futile_score("7k/8/7K/8/8/8/8/2Q5 b - - 0 1", 0, &tried) == 10 && tried == 0);
        CHECK(futile_score("7k/8/7K/8/8/8/8/2Q5 b - - 0 1", read_move("h8g8"), &tried) == 10);
        CHECK(tried == 0);
        /* With none it is stalemate. */
        CHECK(futile_score("7k/5K2/6Q1/8/8/8/8/8 b - - 0 1", 0, &tried) == 0 && tried == 0);
        /* A capture is tried, even one that loses the knight for a pawn. */
        CHECK(futile_score("7k/8/8/8/6n1/8/5P2/K3QR2 b - - 0 1", 0, &tried) == 10 && tried == 1);
    }

    /* Nothing is left out where a line of MAX_PLY half-moves could reach 100. */
    pos = &p;
    p.halfmove = 100 - MAX_PLY - 1;
    CHECK(fifty_out_of_reach());
    p.halfmove++;
    CHECK(!fifty_out_of_reach());
}

/* Looks at the late quiet moves being searched. All that give no check are reduced at
 * first; one that is not beat alpha when it was, and is being searched again. */
static long reduced, again;
static uint8_t most_reduced;
static bool see_late_moves(void *unused)
{
    (void)unused;
    for (uint8_t ply = 0; ply < pos->ply; ply++) {
        bool late = node.move[ply] && node.stage[ply] == QUIETS && node.depth[ply] >= 3
            && node.tried[ply] > LMR_MOVES && !node.checked[ply];
        uint8_t child = ply + 1;
        if (node.reduced[ply]) CHECK(late);
#ifdef EVAL_CLASSIC
        uint8_t less = 1 + (node.depth[ply] >= 4) + (node.depth[ply] >= 6 && node.tried[ply] > 12);
#else
        uint8_t less = 1;
#endif
        CHECK(!node.reduced[ply] || node.reduced[ply] == less);
        most_reduced = node.reduced[ply] > most_reduced ? node.reduced[ply] : most_reduced;
        if (child == pos->ply || node.checked[child]) continue;
        CHECK(node.depth[child] == (node.depth[ply] ? node.depth[ply] - 1 - node.reduced[ply] : 0)
              || !node.move[ply]);
        reduced += node.reduced[ply] > 0;
        again += late && !node.reduced[ply];
    }
    return false;
}

static void test_lmr(void)
{
    reduced = again = 0;
    for (int i = 0; i < N_PERFT; i++) {
        Position p = from_fen(PERFT[i].fen);
        run_fresh(&p, (Limits){ .depth = 5, .nodes = 20000, .stop = see_late_moves });
    }
    Position p = from_fen(PERFT[1].fen);        /* deep enough for the most there is */
    run_fresh(&p, (Limits){ .depth = 7, .nodes = 200000, .stop = see_late_moves });
#ifdef EVAL_CLASSIC
    if (lmr) CHECK(most_reduced == 3);
#else
    if (lmr) CHECK(most_reduced == 1);
#endif
    if (lmr) CHECK(reduced > 0 && again > 0);
    else CHECK(reduced == 0);
}

/* The root tries every legal move in every iteration, whatever is left out below. */
static long root_moves;
static bool see_root_moves(void *unused)
{
    (void)unused;
    root_moves += pos->ply == 0;
    return false;
}

static void test_root_tries_all(void)
{
    for (int i = 0; i < N_PERFT; i++) {
        Position p = from_fen(PERFT[i].fen);
        Move moves[MAX_MOVES];
        root_moves = 0;
        run_fresh(&p, (Limits){ .depth = 3, .stop = see_root_moves });
        CHECK(node.tried[0] == all_legal(&p, moves));       /* in the last one */
        if (!aspiration) CHECK(root_moves == 3 * node.tried[0]);
    }
}

/* Stops as soon as the root searches a move again that beat the best one. */
static bool see_root_again(void *unused)
{
    (void)unused;
    return pvs && pos->ply && !node.narrow[0] && node.best[0] != -INFINITE;
}

/* After an iteration the result is the root's best move and score, also when a move
 * beat it in a narrow window and lost to it when searched again. Until that search
 * is over the move counts as the best. */
static void test_result_is_the_roots(void)
{
    static const char *const REFUTED[] = {      /* found by search, with every feature on */
        "8/PR3pk1/1N3np1/3p4/2rPp2p/b3P1PP/5PK1/8 b - - 0 36",
        "8/3k4/7P/P3p1P1/4K3/8/8/8 b - - 0 52",
    };
    int cut = 0;

    for (int i = 0; i < 2 + 18; i++) {
        Position p = from_fen(i < 2 ? REFUTED[i] : PERFT[i % N_PERFT].fen);
        Move moves[MAX_MOVES];
        for (int j = i < 2 ? 0 : 20, n; j > 0 && (n = all_legal(&p, moves)); j--)
            pos_commit(&p, moves[rnd(n)]);
        if (!all_legal(&p, moves)) continue;
        for (uint8_t depth = 1; depth <= 3; depth++) {
            Result r = run_fresh(&p, (Limits){ .depth = depth });
            CHECK(r.depth == depth);
            CHECK(r.best == node.best_move[0] && r.score == node.best[0]);
            r = run_fresh(&p, (Limits){ .depth = depth, .stop = see_root_again });
            if (r.depth == depth) continue;
            CHECK(r.best == node.move[0] && r.best != node.best_move[0]);
            CHECK(r.score > node.best[0]);
            cut++;
        }
    }
    CHECK(pvs ? cut > 5 : cut == 0);
}

/* Watches the root's window: narrow from depth 3 on, and opened on the side where a
 * score lies outside. */
static int narrow_roots, open_roots;
static bool see_root_window(void *unused)
{
    (void)unused;
    if (pos->ply || node.best[0] != -INFINITE) return false;    /* only the first move */
    if (node.beta[0] == INFINITE && node.alpha[0] == -INFINITE) open_roots++;
    else {
        CHECK(aspiration && node.depth[0] >= 3);
        CHECK(node.beta[0] == INFINITE || node.alpha[0] == -INFINITE
              || node.beta[0] - node.alpha[0] == 2 * ASPIRATION);
        narrow_roots++;
    }
    return false;
}

/* Depths 3 and 4 are searched to the end, also when a score lies outside the window, and
 * the result is that of the last search of the root. That the score is the one without a
 * window is for test_minimax, that a limit leaves a legal move for test_limits. */
static void test_aspiration(void)
{
    static const char *const JUMPS[] = {        /* a deeper search sees far more or less */
        "8/3Q4/p6n/3B4/2P1K3/8/1r2k3/6R1 w - - 0 1", "2K5/8/3R3n/1r1q4/7P/2p5/N7/6k1 b - - 0 1",
        "7K/Bn6/8/8/4p3/4P3/4Pk2/r1q5 b - - 0 1",
    };
    narrow_roots = open_roots = 0;
    for (size_t i = 0; i < N_PERFT + sizeof JUMPS / sizeof *JUMPS; i++) {
        Position p = from_fen(i < N_PERFT ? PERFT[i].fen : JUMPS[i - N_PERFT]);
        for (uint8_t depth = 3; depth <= 4; depth++) {
            Result r = run_fresh(&p, (Limits){ .depth = depth, .stop = see_root_window });
            CHECK(r.depth == depth);
            CHECK(r.best == node.best_move[0] && r.score == node.best[0]);
        }
    }
    CHECK(open_roots > 0 && (narrow_roots > 0) == aspiration);
}

/* Whatever a feature leaves out, a mate it reports is one: a search without such
 * features sees it within the same number of moves. */
static void test_claimed_mates(void)
{
    static const char *const FROM[] = {
        "8/4k3/8/8/8/8/1R6/K6Q w - - 0 1", "8/8/3k4/8/8/2Q5/8/K7 w - - 0 1",
        "4k3/pp4pp/8/8/8/8/PP4PP/R2QK3 w - - 0 1", "r3k3/1p3p2/8/8/8/8/1P3P2/3RK2R w - - 0 1",
        "3qk3/3pp3/8/8/8/8/3PP3/R2QK2R b - - 0 1", "k7/2p5/8/3N4/8/8/5P2/1R2K3 w - - 0 1",
    };
    int claims = 0;

    for (int game = 0; game < 120; game++) {
        Position p = from_fen(FROM[game % 6]);
        Move moves[MAX_MOVES];
        for (int move = 0, n; move < 16 && (n = all_legal(&p, moves)); move++) {
            /* Whole iterations only: in one cut short, the best so far may be mated
             * where a move not yet tried is not. */
            uint8_t depth = run_fresh(&p, (Limits){ .nodes = 1000 }).depth;
            Result r = run_fresh(&p, (Limits){ .depth = depth ? depth : 1 });
            int plies = MATE_SCORE - abs(r.score);
            if (plies <= 6) {
                char fen[96];
                pos_to_fen(&p, fen);
                Position same = from_fen(fen);      /* without its history */
                uint8_t was[N_FEATURES];
                for (size_t i = 0; i < N_FEATURES; i++) {
                    was[i] = *OPTIONS[i].value;
                    *OPTIONS[i].value = was[i] && FEATURES[i].exact;
                }
                Result real = run_fresh(&same, (Limits){ .depth = plies ? plies : 1 });
                if (r.score > 0 ? real.score < r.score : real.score > r.score) {
                    fprintf(stderr, "%s: claimed %d, really %d\n", fen, r.score, real.score);
                    exit(1);
                }
                for (size_t i = 0; i < N_FEATURES; i++) *OPTIONS[i].value = was[i];
                claims++;
            }
            pos_commit(&p, move % 2 ? moves[rnd(n)] : r.best);
        }
    }
    CHECK(claims > 10);
}

/* What holds for every search, whatever is on. */
static void test_rules(void)
{
    test_mates();
    test_mates_from_the_table();
    test_long_mate_in_the_table();
    test_no_legal_moves();
    test_limits();
    test_repeated_searches_are_nodes();
    test_interrupted_iteration();
    test_best_move_goes_first();
    test_deep();
    test_repetition();
    test_fifty_moves();
    test_reproducible();
    test_every_move_once();
    test_history();
    test_see_prune();
    test_delta();
#ifdef EVAL_CLASSIC
    test_near();
#endif
    test_delta_and_the_last_piece();
    test_qtable();
    test_nullmove();
    test_check_ext();
    test_rfp();
    test_futility();
    test_lmr();
    test_root_tries_all();
    test_result_is_the_roots();
    test_aspiration();
    test_claimed_mates();
}

/* What the sizes of the table and the move storage can break. */
static void test_sizes(void)
{
    test_table_size();
    test_mates();
    test_limits();
    test_move_storage();
    test_reproducible();
}

/* Turns on the one feature, or all for N_FEATURES. */
static void set_features(size_t only)
{
    exact = true;
    for (size_t i = 0; i < N_FEATURES; i++) {
        bool on = i == only || only == N_FEATURES;
        search_set_option(FEATURES[i].name, on);
        exact &= !on || FEATURES[i].exact;
    }
}

/* Uneven time: never over twice the nodes, and at the usual number unless the search is in trouble;
 * less where nothing changes; without it the limit is kept to the node. */
static void test_uneven(void)
{
    int fewer = 0, more = 0;

    for (int i = 0; i < 40; i++) {
        Position p = from_fen(START);
        Result r;

        for (int ply = 0; ply < 10 + i; ply++) {
            Move moves[MAX_MOVES];
            int n = legal_moves(&p, moves);
            if (!n) break;
            pos_commit(&p, moves[rnd(n)]);
        }
        r = run_fresh(&p, (Limits){ .nodes = 1000, .uneven = true });
        CHECK(r.nodes <= 2000);
        if (!r.best) continue;
        fewer += r.nodes < 1000;
        more += r.nodes > 1000;
        if (r.nodes < 1000 && r.score < MATE_FOUND && r.score > -MATE_FOUND) CHECK(r.nodes >= 500);
        r = run_fresh(&p, (Limits){ .nodes = 1000 });
        CHECK(r.nodes == 1000 || r.depth == MAX_PLY);
        /* It is a share of the node limit, so without one it changes nothing. */
        Result fixed = run_fresh(&p, (Limits){ .depth = 3 });
        r = run_fresh(&p, (Limits){ .depth = 3, .uneven = true });
        CHECK(r.best == fixed.best && r.score == fixed.score && r.nodes == fixed.nodes && r.depth == fixed.depth);
    }
    printf("uneven time: of 40 searches %d shorter, %d longer\n", fewer, more);
    CHECK(fewer > 0 && more > 0);
}

int main(void)
{
    /* Built with other sizes, only what depends on them, with the features as they are. */
    if (TT_ENTRIES != 512 || STORAGE_MOVES != USUAL_MOVES) {
        exact = false;
        test_sizes();
        printf("test_search with %d entries and %d moves: ok\n", TT_ENTRIES, STORAGE_MOVES);
        return 0;
    }
    test_table_size();
    test_replacement();
    test_three_places();
    test_options();
    test_move_bounds();
    test_uneven();
    test_bare_king();
    test_bare_king_is_mated();
    for (size_t only = 0; only <= N_FEATURES; only++) {
        set_features(only);
        test_rules();
        if (only == 0 || only == N_FEATURES) test_move_storage();       /* slow */
    }
    for (size_t i = 0; i < N_FEATURES; i++)
        search_set_option(FEATURES[i].name, FEATURES[i].exact);
    test_minimax();
    test_table_with_checks();
    search_set_option("qtable", 0);
    test_table_with_checks();
    search_set_option("check_ext", 0);      /* like qtable it lets entries come from other plies */
    test_table_keeps_the_score();
    printf("test_search: ok\n");
    return 0;
}
