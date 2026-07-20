#include "board.h"
#include "movegen.h"
#include <stdio.h>
#include <string.h>

static unsigned rng_state = 0xC4155A17u;

static unsigned next_rand(void) {
    rng_state = rng_state * 1664525u + 1013904223u;
    return rng_state;
}

static int verify_position(Board *b, const char *label) {
    Move moves[CREF_MAX_MOVES];
    int i, n = gen_legal(b, moves);
    for (i = 0; i < n; i++) {
        Undo u;
        int direct, full;
        make_move(b, moves[i], &u);
        direct = move_gives_check(b, moves[i]);
        full = in_check(b);
        unmake_move(b, moves[i], &u);
        if (direct != full) {
            char uci[8];
            move_to_uci(moves[i], uci);
            fprintf(stderr, "FAIL %s %s: direct=%d full=%d\n",
                    label, uci, direct, full);
            return 0;
        }
    }
    return 1;
}

int main(void) {
    static const char *targeted[] = {
        "r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1",
        "4k3/8/8/3pP3/8/8/8/4R1K1 w - d6 0 1",
        "4k3/P7/8/8/8/8/8/4K3 w - - 0 1",
        "4k3/8/8/8/8/3B4/4N3/4R1K1 w - - 0 1"
    };
    static const char *start =
        "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";
    Board b;
    int i, ply;

    for (i = 0; i < (int)(sizeof(targeted) / sizeof(targeted[0])); i++) {
        if (board_from_fen(&b, targeted[i]) || !verify_position(&b, "targeted"))
            return 1;
    }

    board_from_fen(&b, start);
    for (ply = 0; ply < 2000; ply++) {
        Move moves[CREF_MAX_MOVES];
        Undo u;
        int n;
        if (!verify_position(&b, "playout")) return 1;
        n = gen_legal(&b, moves);
        if (!n || b.halfmove >= 100) {
            board_from_fen(&b, start);
            continue;
        }
        make_move(&b, moves[next_rand() % (unsigned)n], &u);
    }
    puts("move_gives_check: PASS");
    return 0;
}
