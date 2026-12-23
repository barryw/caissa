/* Command line for the C model. Host only: nothing here goes to the 6502.
 *
 *   model perft FEN DEPTH    count the legal move sequences of that length
 *   model                    read commands from standard input, one per line:
 *
 *     new                                        forget the last game; first position
 *     position startpos|fen FEN [moves MOVE...]  moves as in e2e4, a7a8q
 *     option NAME VALUE                          VALUE is an integer
 *     go nodes N [depth D]                       N may be 0, no limit, if D is given
 *     quit                                       as does the end of input
 *
 * Only go answers, with one line: move MOVE score CP nodes N depth D. The move
 * is 0000 when there is no legal move. Anything else on input is an error: a
 * message on standard error and exit status 1, never a guess at the meaning.
 */
#define _POSIX_C_SOURCE 200809L   /* getline */

#include "moves.h"
#include "search.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define START_FEN "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"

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

/* ---- line protocol ---- */

static void fail(const char *format, ...)
{
    va_list args;

    va_start(args, format);
    fputs("model: ", stderr);
    vfprintf(stderr, format, args);
    fputc('\n', stderr);
    va_end(args);
    exit(1);
}

static void move_text(const Position *p, Move m, char out[6])
{
    uint8_t from = move_from(m), to = move_to(m);
    bool promotes = PIECE_TYPE(p->board[from]) == PAWN && ((to >> 4) == 0 || (to >> 4) == 7);

    snprintf(out, 6, "%c%c%c%c%c", 'a' + (from & 7), '1' + (from >> 4), 'a' + (to & 7),
             '1' + (to >> 4), promotes ? "..nbrq"[move_promotion(m)] : '\0');
}

static Move find_legal_move(const Position *p, const char *text)
{
    Move moves[MAX_MOVES];
    int n = gen_captures(p, moves);

    n += gen_quiets(p, moves + n);
    for (int i = 0; i < n; i++) {
        char s[6];
        move_text(p, moves[i], s);
        if (!strcmp(s, text) && move_legal(p, moves[i])) return moves[i];
    }
    return 0;
}

/* The number that makes up all of text, or an error. */
static long long read_integer(const char *text, long long min, long long max)
{
    char *end;
    long long n;

    if (!text) fail("a number is missing");
    errno = 0;
    n = strtoll(text, &end, 10);
    if (end == text || *end || errno || n < min || n > max)
        fail("not a number from %lld to %lld: %s", min, max, text);
    return n;
}

/* args: startpos|fen FEN [moves MOVE...] */
static void read_position(Position *p, char *args)
{
    char *moves = strstr(args, " moves ");

    if (moves) {
        *moves = '\0';
        moves += strlen(" moves ");
    }
    if (!strcmp(args, "startpos")) pos_from_fen(p, START_FEN);
    else if (strncmp(args, "fen ", 4)) fail("position needs startpos or fen: %s", args);
    else if (!pos_from_fen(p, args + 4)) fail("bad FEN: %s", args + 4);
    for (char *text = moves ? strtok(moves, " ") : NULL; text; text = strtok(NULL, " ")) {
        Move m = find_legal_move(p, text);
        if (!m) fail("illegal move: %s", text);
        pos_commit(p, m);
    }
}

static void read_option(char *args)
{
    char *name = strtok(args, " "), *value = strtok(NULL, " ");

    if (!name || !value || strtok(NULL, " ")) fail("usage: option NAME VALUE");
    if (!search_set_option(name, read_integer(value, INT16_MIN, INT16_MAX)))
        fail("unknown option: %s", name);
}

/* args: nodes N [depth D] */
static void go(Position *p, char *args)
{
    Limits limits = { 0 };
    Result result;
    char best[6] = "0000", *word = strtok(args, " ");

    if (!word || strcmp(word, "nodes")) fail("usage: go nodes N [depth D]");
    limits.nodes = read_integer(strtok(NULL, " "), 0, UINT32_MAX);
    word = strtok(NULL, " ");
    if (word) {
        if (strcmp(word, "depth")) fail("usage: go nodes N [depth D]");
        limits.depth = read_integer(strtok(NULL, " "), 1, MAX_PLY);
        if (strtok(NULL, " ")) fail("usage: go nodes N [depth D]");
    }
    if (!limits.nodes && !limits.depth) fail("go needs a limit");

    search(p, &limits, &result);
    if (result.best) move_text(p, result.best, best);
    printf("move %s score %d nodes %lu depth %d\n", best, result.score,
           (unsigned long)result.nodes, result.depth);
    if (fflush(stdout)) fail("cannot write the answer");
}

static int run_protocol(void)
{
    Position p;
    char *line = NULL;
    size_t size = 0;
    ssize_t length;

    pos_from_fen(&p, START_FEN);
    while ((length = getline(&line, &size, stdin)) >= 0) {
        if (length && line[length - 1] == '\n') line[--length] = '\0';
        if (strlen(line) != (size_t)length) fail("a line holds a NUL byte");
        if (!strcmp(line, "quit")) break;
        if (!strcmp(line, "new")) {
            search_clear();
            pos_from_fen(&p, START_FEN);
        }
        else if (!strncmp(line, "position ", 9)) read_position(&p, line + 9);
        else if (!strncmp(line, "option ", 7)) read_option(line + 7);
        else if (!strncmp(line, "go ", 3)) go(&p, line + 3);
        else fail("unknown command: %s", line);
    }
    if (ferror(stdin)) fail("cannot read the input");
    free(line);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 1) return run_protocol();
    if (!strcmp(argv[1], "perft")) return run_perft(argc - 2, argv + 2);
    fprintf(stderr, "usage: model [perft FEN DEPTH]\n");
    return 2;
}
