/* Command line for the C model. Host only: nothing here goes to the 6502.
 *
 *   model perft FEN DEPTH    count the legal move sequences of that length
 */
#include "moves.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned long long perft(Position *p, int depth)
{
    Move moves[MAX_MOVES];
    unsigned long long total = 0;
    bool checked = in_check(p);
    int n;

    if (depth == 0) return 1;
    n = gen_captures(p, moves);
    n += gen_quiets(p, moves + n);
    for (int i = 0; i < n; i++) {
        if (!move_legal_if(p, moves[i], checked)) continue;
        if (depth == 1) { total++; continue; }
        pos_make(p, moves[i]);
        total += perft(p, depth - 1);
        pos_unmake(p);
    }
    return total;
}

static int run_perft(int argc, char **argv)
{
    Position p;
    char *end;
    long depth;

    if (argc != 2) {
        fprintf(stderr, "usage: model perft FEN DEPTH\n");
        return 2;
    }
    if (!pos_from_fen(&p, argv[0])) {
        fprintf(stderr, "bad FEN: %s\n", argv[0]);
        return 2;
    }
    depth = strtol(argv[1], &end, 10);
    if (end == argv[1] || *end || depth < 0 || depth > MAX_PLY) {
        fprintf(stderr, "depth must be 0 to %d: %s\n", MAX_PLY, argv[1]);
        return 2;
    }
    printf("%llu\n", perft(&p, depth));
    return 0;
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "perft")) return run_perft(argc - 2, argv + 2);
    fprintf(stderr, "usage: model perft FEN DEPTH\n");
    return 2;
}
