/* Command line for the C model. Host only: nothing here goes to the 6502.
 *
 *   model perft FEN DEPTH    count the legal move sequences of that length
 *   model gen SEED GAMES NODES OUT [MOVES]
 *                            play itself and record positions for training
 *   model evaluate IN OUT    write eval() of each position in self-play data
 *   model features           EVAL=classic only: name the evaluation's groups of features and their sizes
 *   model features IN OUT    and write the features of each position in self-play data
 *   model                    read commands from standard input, one per line:
 *
 *     new                                        forget the last game; first position
 *     position startpos|fen FEN [moves MOVE...]  moves as in e2e4, a7a8q
 *     option NAME VALUE                          VALUE is an integer
 *     go nodes N [depth D]                       N may be 0, no limit, if D is given
 *     hash                                       of the position, for the opening book
 *     quit                                       as does the end of input
 *
 * go answers with one line, move MOVE score CP nodes N depth D, and hash with hash and 8 hex digits; the
 * others do not answer. The move is 0000 when there is no legal move. Anything else on input is an error: a
 * message on standard error and exit status 1, never a guess at the meaning.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L   /* getline */
#endif

#include "moves.h"
#include "search.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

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

static int legal_moves(const Position *p, Move *out)
{
    Move moves[MAX_MOVES];
    int n = gen_captures(p, moves), legal = 0;
    bool checked = in_check(p);

    n += gen_quiets(p, moves + n);
    for (int i = 0; i < n; i++)
        if (move_legal_if(p, moves[i], checked)) out[legal++] = moves[i];
    return legal;
}

static Move find_legal_move(const Position *p, const char *text)
{
    Move moves[MAX_MOVES];
    int n = legal_moves(p, moves);

    for (int i = 0; i < n; i++) {
        char s[6];
        move_text(p, moves[i], s);
        if (!strcmp(s, text)) return moves[i];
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
        else if (!strcmp(line, "hash")) {
            printf("hash %08lx\n", (unsigned long)p.hash);
            if (fflush(stdout)) fail("cannot write the answer");
        }
        else fail("unknown command: %s", line);
    }
    if (ferror(stdin)) fail("cannot read the input");
    free(line);
    return 0;
}

/* ---- self-play ----
 *
 * OUT gets records of 36 bytes; tools/train/dataset.py reads them:
 *
 *    0-31  board, 4 bits per square, a1 first and in the low half of its byte;
 *          the codes of position.h
 *      32  side to move, 0 White
 *      33  result of the game from White's view: 0 lost, 1 draw, 2 won
 *   34-35  search score from White's view, little-endian
 *
 * A record of 36 bytes 0xFF ends every game. MOVES gets one line per game:
 * result, what ended it, and all its moves. */

#define RECORD_SIZE 36
#define OPENING_PLIES 8         /* random half-moves before the first search */
#define GAME_PLIES 300          /* a game this long is drawn */

typedef struct {
    int plies, records;
    uint32_t hashes[GAME_PLIES + 1];            /* of every position, by ply */
    char moves[GAME_PLIES][6];
    uint8_t record[GAME_PLIES][RECORD_SIZE];
} Game;

/* Mixes all bits of x into all bits of the result; no two x give the same. */
static uint64_t mix(uint64_t x)
{
    x ^= x >> 31;
    x *= 0x6A09E667F3BCC909u;   /* odd, from the square root of 2 */
    x ^= x >> 29;
    x *= 0xBB67AE8584CAA73Bu;   /* odd, from the square root of 3 */
    return x ^ x >> 32;
}

/* A number from 0 to n - 1, each equally likely. */
static uint32_t random_below(uint64_t *state, uint32_t n)
{
    uint64_t r, reject = -(uint64_t)n % n;      /* 2^64 mod n */

    do r = mix(*state += 0x9E3779B97F4A7C15u); while (r < reject);
    return r % n;
}

/* No mate can be reached: at most one knight or bishop beside the kings, or
 * only bishops, all on squares of one colour. */
static bool insufficient_material(const Position *p)
{
    int knights = 0, bishops[2] = { 0, 0 };

    for (int side = 0; side < 2; side++)
        for (int i = 1; i < 16; i++) {          /* slot 0 is the king */
            uint8_t sq = p->list_sq[side][i], type;
            if (sq == NONE) continue;
            type = PIECE_TYPE(p->list_piece[side][i]);
            if (type == KNIGHT) knights++;
            else if (type == BISHOP) bishops[((sq >> 4) + sq) & 1]++;
            else return false;
        }
    if (knights) return knights == 1 && !bishops[0] && !bishops[1];
    return !bishops[0] || !bishops[1];
}

/* What ends the game here, or NULL. *result is from White's view, as in a record. */
static const char *game_end(const Position *p, const Game *game, uint8_t *result)
{
    Move moves[MAX_MOVES];
    int seen = 0;

    *result = 1;
    if (!legal_moves(p, moves)) {
        if (!in_check(p)) return "stalemate";
        *result = p->side == WHITE ? 0 : 2;
        return "checkmate";
    }
    if (insufficient_material(p)) return "insufficient";
    if (p->halfmove >= 100) return "fifty";
    for (int i = 0; i <= game->plies; i++) seen += game->hashes[i] == p->hash;
    if (seen >= 3) return "threefold";
    return game->plies == GAME_PLIES ? "length" : NULL;
}

static void play(Position *p, Game *game, Move m)
{
    move_text(p, m, game->moves[game->plies]);
    pos_commit(p, m);
    game->hashes[++game->plies] = p->hash;
}

/* Starts a game with random moves, drawing again if they end it. */
static void open_game(Position *p, Game *game, uint64_t *random)
{
    Move moves[MAX_MOVES];
    uint8_t result;

    do {
        pos_from_fen(p, START_FEN);
        game->plies = game->records = 0;
        game->hashes[0] = p->hash;
        while (game->plies < OPENING_PLIES && !game_end(p, game, &result))
            play(p, game, moves[random_below(random, legal_moves(p, moves))]);
    } while (game_end(p, game, &result));
}

/* Is the position quiet enough to learn from, going by the best move? */
static bool is_quiet(const Position *p, Move best)
{
    uint8_t to = move_to(best);
    bool pawn = PIECE_TYPE(p->board[move_from(best)]) == PAWN;

    if (in_check(p) || p->board[to] != EMPTY) return false;
    return !pawn || (to != p->ep && (to >> 4) != 0 && (to >> 4) != 7);
}

static void add_record(const Position *p, Game *game, int16_t score)
{
    uint8_t *record = game->record[game->records++];
    uint16_t white = p->side == WHITE ? score : -score;

    for (int i = 0; i < 32; i++) {
        uint8_t sq = (i >> 2) << 4 | (i & 3) << 1;      /* the first of its two squares */
        record[i] = p->board[sq] | p->board[sq + 1] << 4;
    }
    record[32] = p->side;
    record[34] = white & 0xFF;
    record[35] = white >> 8;
}

/* Plays one game out; returns what ended it. */
static const char *play_game(Game *game, uint64_t random, uint32_t nodes, uint8_t *result)
{
    Position p;
    Limits limits = { .nodes = nodes };
    Result found;
    const char *end;

    open_game(&p, game, &random);
    search_clear();             /* a game depends on nothing played before it */
    while (!(end = game_end(&p, game, result))) {
        search(&p, &limits, &found);
        if (found.depth && is_quiet(&p, found.best)) add_record(&p, game, found.score);
        play(&p, game, found.best);
    }
    for (int i = 0; i < game->records; i++) game->record[i][33] = *result;
    return end;
}

/* The temporary file behind create_output, removed on any exit while it is still
 * there. */
static char *unfinished;

static void remove_unfinished(void)
{
    if (unfinished) unlink(unfinished);
}

/* Opens a file that must not exist yet. */
static FILE *create(const char *path)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0666);
    FILE *f = fd < 0 ? NULL : fdopen(fd, "wb");

    if (!f) fail("cannot create %s: %s", path, strerror(errno));
    return f;
}

static void close_written(FILE *f, const char *path)
{
    bool failed = ferror(f);

    if (fclose(f) || failed) fail("cannot write %s", path);
}

/* Opens PATH.tmp, which only finish_output renames to path. Its creation also
 * keeps a second run off the same path. One output at a time. */
static FILE *create_output(const char *path)
{
    char *temporary = malloc(strlen(path) + sizeof ".tmp");
    FILE *f;

    if (!*path) fail("OUT is empty");
    if (!temporary) fail("out of memory");
    sprintf(temporary, "%s.tmp", path);
    atexit(remove_unfinished);
    f = create(temporary);
    unfinished = temporary;
    if (!access(path, F_OK)) fail("%s exists", path);
    return f;
}

static void finish_output(FILE *f, const char *path)
{
    close_written(f, unfinished);
    if (rename(unfinished, path)) fail("cannot write %s: %s", path, strerror(errno));
    free(unfinished);
    unfinished = NULL;
}

static int run_gen(int argc, char **argv)
{
    static Game game;
    static const char *const RESULT_TEXT[] = { "0-1", "1/2-1/2", "1-0" };
    uint8_t separator[RECORD_SIZE];
    uint64_t seed;
    uint32_t games, nodes;
    const char *out_path, *moves_path;
    FILE *out, *moves = NULL;

    if (argc != 4 && argc != 5) {
        fprintf(stderr, "usage: model gen SEED GAMES NODES OUT [MOVES]\n");
        return 2;
    }
    seed = read_integer(argv[0], 0, INT64_MAX);
    games = read_integer(argv[1], 1, UINT32_MAX);
    nodes = read_integer(argv[2], 1, UINT32_MAX);
    out_path = argv[3];
    moves_path = argc == 5 ? argv[4] : NULL;
    if (moves_path && !strcmp(moves_path, out_path)) fail("MOVES and OUT are one file");

    out = create_output(out_path);
    if (moves_path) moves = create(moves_path);

    memset(separator, 0xFF, sizeof separator);
    for (uint32_t i = 0; i < games; i++) {
        uint8_t result;
        const char *end = play_game(&game, mix(mix(seed) + i), nodes, &result);

        if (fwrite(game.record, RECORD_SIZE, game.records, out) != (size_t)game.records
            || fwrite(separator, RECORD_SIZE, 1, out) != 1)
            fail("cannot write %s", unfinished);
        if (!moves) continue;
        fprintf(moves, "%s %s", RESULT_TEXT[result], end);
        for (int j = 0; j < game.plies; j++) fprintf(moves, " %s", game.moves[j]);
        fputc('\n', moves);
        if (ferror(moves)) fail("cannot write %s", moves_path);
    }
    if (moves) close_written(moves, moves_path);
    finish_output(out, out_path);
    return 0;
}

/* ---- positions of self-play data, for training and tests ---- */

static void read_record(Position *p, const uint8_t record[RECORD_SIZE], long number)
{
    static const char LETTER[] = ".PNBRQK..pnbrqk.";
    char fen[96], *s = fen;

    for (int rank = 7; rank >= 0; rank--) {
        for (int file = 0; file < 8; file++) {
            uint8_t both = record[rank << 2 | file >> 1], piece = file & 1 ? both >> 4 : both & 15;
            *s++ = piece ? LETTER[piece] : '1';
            /* A run of empty squares is one digit. */
            if (!piece && file && s[-2] >= '1' && s[-2] <= '8') { s--; s[-1]++; }
        }
        *s++ = rank ? '/' : ' ';
    }
    sprintf(s, "%c - - 0 1", record[32] ? 'b' : 'w');
    if (record[32] > 1 || !pos_from_fen(p, fen)) fail("record %ld is no position: %s", number, fen);
}

/* OUT gets one little-endian word per position of IN, eval() for the side to move; separators are left out. */
static int run_evaluate(int argc, char **argv)
{
    uint8_t record[RECORD_SIZE];
    size_t size;
    FILE *in, *out;

    if (argc != 2) {
        fprintf(stderr, "usage: model evaluate IN OUT\n");
        return 2;
    }
    in = fopen(argv[0], "rb");
    if (!in) fail("cannot open %s: %s", argv[0], strerror(errno));
    out = create_output(argv[1]);
    for (long n = 0; (size = fread(record, 1, RECORD_SIZE, in)) == RECORD_SIZE; n++) {
        Position p;
        uint16_t score;

        if (record[32] == 0xFF) continue;       /* separator */
        read_record(&p, record, n);
        score = eval(&p);
        putc(score & 0xFF, out);
        putc(score >> 8, out);
    }
    if (size || ferror(in)) fail("cannot read %s to the end of a record", argv[0]);
    fclose(in);
    finish_output(out, argv[1]);
    return 0;
}

#ifdef EVAL_CLASSIC
/* OUT gets cells of 4 bytes, two little-endian words; tools/train/fit_classic.py reads them. Every position, in
 * the order of IN, has a cell 0xFFFF, phase; a cell 0xFFFE, eval() from White's view; and one cell for each feature
 * whose count is not 0: its number, the count of White less that of Black. Separators are left out. */
static void put_cell(FILE *out, uint16_t a, uint16_t b)
{
    putc(a & 0xFF, out);
    putc(a >> 8, out);
    putc(b & 0xFF, out);
    putc(b >> 8, out);
}

static int run_features(int argc, char **argv)
{
    uint8_t record[RECORD_SIZE];
    size_t size;
    FILE *in, *out;

    if (argc == 0) {
        for (const FeatureGroup *g = eval_groups; g->name; g++) printf("%s %d\n", g->name, g->count);
        return 0;
    }
    if (argc != 2) {
        fprintf(stderr, "usage: model features [IN OUT]\n");
        return 2;
    }
    in = fopen(argv[0], "rb");
    if (!in) fail("cannot open %s: %s", argv[0], strerror(errno));
    out = create_output(argv[1]);
    for (long n = 0; (size = fread(record, 1, RECORD_SIZE, in)) == RECORD_SIZE; n++) {
        Position p;
        int8_t count[EVAL_FEATURES];

        if (record[32] == 0xFF) continue;       /* separator */
        read_record(&p, record, n);
        put_cell(out, 0xFFFF, eval_features(&p, count));
        put_cell(out, 0xFFFE, p.side == WHITE ? eval(&p) : -eval(&p));
        for (int i = 0; i < EVAL_FEATURES; i++)
            if (count[i]) put_cell(out, i, count[i]);
    }
    if (size || ferror(in)) fail("cannot read %s to the end of a record", argv[0]);
    fclose(in);
    finish_output(out, argv[1]);
    return 0;
}
#endif

int main(int argc, char **argv)
{
    if (argc == 1) return run_protocol();
    if (!strcmp(argv[1], "perft")) return run_perft(argc - 2, argv + 2);
    if (!strcmp(argv[1], "gen")) return run_gen(argc - 2, argv + 2);
    if (!strcmp(argv[1], "evaluate")) return run_evaluate(argc - 2, argv + 2);
#ifdef EVAL_CLASSIC
    if (!strcmp(argv[1], "features")) return run_features(argc - 2, argv + 2);
#endif
    fprintf(stderr, "usage: model [perft FEN DEPTH | gen SEED GAMES NODES OUT [MOVES]"
                    " | evaluate IN OUT]\n");
    return 2;
}
