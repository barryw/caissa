#include "board.h"
#include "movegen.h"
#include "search.h"
#include "eval.h"
#include <stdio.h>
#include <stdlib.h>

static int failures;
static int polls;
static int stop_after;

static void check(int ok, const char *what) {
    if (!ok) {
        fprintf(stderr, "FAIL: %s\n", what);
        failures++;
    }
}

static int deadline_poll(void) {
    polls++;
    return polls >= stop_after;
}

static int move_is_legal(Board *b, Move want) {
    Move moves[256];
    int i, n = gen_legal(b, moves);
    for (i = 0; i < n; i++)
        if (moves[i].from == want.from && moves[i].to == want.to &&
            moves[i].promo == want.promo)
            return 1;
    return 0;
}

int main(void) {
    Board b;
    SearchInfo si;
    Move m;
    const char *start = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";

    eval_reset_weights();
    search_reset_config();
    search_set_book_enabled(0);
    check(search_level_seconds(SEARCH_LEVEL_EASY) == 5, "easy is 5 seconds");
    check(search_level_seconds(SEARCH_LEVEL_MEDIUM) == 15, "medium is 15 seconds");
    check(search_level_seconds(SEARCH_LEVEL_HARD) == 45, "hard is 45 seconds");
    check(search_level_seconds(SEARCH_LEVEL_EXPERT) == 120, "expert is 120 seconds");

    board_from_fen(&b, start);
    polls = 0; stop_after = 1000000;
    search_set_budget(0);
    search_set_stop_callback(deadline_poll, 1);
    m = search_bestmove(&b, 2, NULL, 0, &si);
    check(move_is_legal(&b, m), "unlimited callback search returns legal move");
    check(si.qnodes > 0, "fixture enters quiescence");
    check(si.effort_nodes == si.nodes + si.qnodes, "effort charges main plus qnodes");
    check((hash_t)polls == si.effort_nodes, "poll interval charges every main/q node");

    board_from_fen(&b, start);
    polls = 0; stop_after = 5;
    search_set_stop_callback(deadline_poll, 1);
    m = search_bestmove(&b, 6, NULL, 0, &si);
    check(polls == 5, "deadline callback stops at requested poll");
    check(si.effort_nodes == 5, "interrupted work is fully accounted");
    check(si.depth == 0, "partial first iteration is discarded");
    check(move_is_legal(&b, m), "deadline fallback is legal");

    board_from_fen(&b, start);
    polls = 0; stop_after = 1000000;
    search_set_stop_callback(deadline_poll, 64);
    search_set_budget(17);
    m = search_bestmove(&b, 6, NULL, 0, &si);
    check(si.effort_nodes == 17, "node limit includes quiescence work");
    check(move_is_legal(&b, m), "node-limited fallback is legal");

    search_clear_limits();
    if (failures) return 1;
    puts("search limits: PASS");
    return 0;
}
