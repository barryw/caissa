#include "board.h"
#include "movegen.h"
#include "search.h"
#include "eval.h"
#include <stdio.h>

static int polls;
static int stop_now(void) { polls++; return 1; }

int main(void) {
    Board b;
    SearchInfo info;
    Move legal[CREF_MAX_MOVES], best;
    int i, n, found = 0;
    board_from_fen(&b,
        "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1");
    eval_reset_weights();
    search_reset_config();
    search_set_book_enabled(0);
    search_set_stop_callback(stop_now, 1);
    best = search_bestmove(&b, 6, 0, 0, &info);
    search_clear_limits();
    n = gen_legal(&b, legal);
    for (i = 0; i < n; i++)
        if (legal[i].from == best.from && legal[i].to == best.to &&
            legal[i].promo == best.promo) found = 1;
    if (polls != 1 || info.depth != 2 || !found) {
        fprintf(stderr, "Nova floor failed: polls=%d depth=%d legal=%d\n",
                polls, info.depth, found);
        return 1;
    }
    puts("Nova mandatory d2 safety floor: PASS");
    return 0;
}
