#include "board.h"
#include "movegen.h"
#include "search.h"
#include "eval.h"
#include <stdio.h>

static int failures;

static void ok(int cond, const char *msg) {
    printf("  [%s] %s\n", cond ? "ok " : "BAD", msg);
    if (!cond) failures++;
}

static int allows_mate_in_one(Board *b, Move root) {
    Move replies[CREF_MAX_MOVES], evasions[CREF_MAX_MOVES];
    Undo ru;
    int i, n, mate = 0;
    make_move(b, root, &ru);
    n = gen_legal(b, replies);
    for (i = 0; i < n; i++) {
        Undo u;
        make_move(b, replies[i], &u);
        if (in_check(b) && gen_legal(b, evasions) == 0) mate = 1;
        unmake_move(b, replies[i], &u);
        if (mate) break;
    }
    unmake_move(b, root, &ru);
    return mate;
}

static int hangs_piece(Board *b, Move root) {
    Move replies[CREF_MAX_MOVES];
    Undo u;
    int i, n, hangs = 0;
    make_move(b, root, &u);
    n = gen_legal(b, replies);
    for (i = 0; i < n; i++) {
        int victim = (replies[i].flags & MF_EP) ? PT_PAWN : PT(b->sq[replies[i].to]);
        if ((replies[i].flags & MF_CAPTURE) && victim >= PT_KNIGHT &&
            victim <= PT_QUEEN && see(b, replies[i]) > 0) {
            hangs = 1;
            break;
        }
    }
    unmake_move(b, root, &u);
    return hangs;
}

static Move cutoff_move(const char *fen, SearchInfo *info) {
    Board b;
    board_from_fen(&b, fen);
    eval_reset_weights();
    search_reset_config();
    search_set_budget(1);
    {
        Move m = search_bestmove(&b, 6, 0, 0, info);
        search_clear_limits();
        return m;
    }
}

int main(void) {
    SearchInfo info;
    Board b;
    Move m;

    m = cutoff_move("6k1/2b5/8/8/7q/8/5PPP/6K1 w - - 0 1", &info);
    board_from_fen(&b, "6k1/2b5/8/8/7q/8/5PPP/6K1 w - - 0 1");
    ok(info.depth == 0, "test forces the pre-iteration fallback");
    ok(!allows_mate_in_one(&b, m), "fallback rejects mate-in-one when a defense exists");

    m = cutoff_move("3r2k1/8/8/8/8/8/4P3/3Q2K1 w - - 0 1", &info);
    board_from_fen(&b, "3r2k1/8/8/8/8/8/4P3/3Q2K1 w - - 0 1");
    ok(!hangs_piece(&b, m), "fallback does not leave a queen en prise when it can be saved");

    puts(failures ? "search safety: FAIL" : "search safety: PASS");
    return failures ? 1 : 0;
}
