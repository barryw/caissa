/* Iterative deepening alpha-beta with quiescence and a transposition table.
 *
 * Reference for the 6502 core: no recursion, no heap, and state that is bytes
 * and words indexed by ply. The order in which moves are tried is part of it.
 */
#include "search.h"
#include "moves.h"

#include <string.h>

/* Beyond every score. In 16 bits the difference of two scores or bounds can overflow:
 * beta - alpha reaches 60,002, and beta less a static evaluation over 40,000. C computes
 * them in int. A test for equality survives the wraparound; a signed compare on the 6502
 * must take the overflow flag into account. */
#define INFINITE 30001
/* Scores from here on are mates: no evaluation reaches it. A mate read from the
 * table can end more than MAX_PLY half-moves from the root, so MAX_PLY gives no
 * tighter bound. */
#define MATE_FOUND 20000

uint32_t search_no_room;

/* ---- features ---- */

/* Each can be turned off, to measure what it is worth. */
static uint8_t see_prune = 1;   /* quiescence leaves out losing captures */
static uint8_t delta = 1;       /* and those that win too little to reach alpha */
static uint8_t qtable = 1;      /* and it uses the table too */
static uint8_t pvs = 1;         /* later moves need only prove that they are no better */
static uint8_t aspiration = 1;  /* the root first looks for a score near the last one */
static uint8_t nullmove = 1;    /* a side that can afford to pass needs no search */
static uint8_t killers = 1;     /* quiet moves that refuted a node of the same ply come early */
static uint8_t history = 1;     /* then those that refuted nodes anywhere */
static uint8_t check_ext = 1;   /* a move that gives check costs no depth */
static uint8_t rfp = 1;         /* near the leaves, being far above beta is enough */
static uint8_t futility = 1;    /* and far below alpha, quiet moves are not worth trying */
static uint8_t lmr = 1;         /* late quiet moves must beat alpha with a ply less first */
#ifdef EVAL_CLASSIC
static uint8_t lazy = 1;        /* an estimate that is far from all that the node compares it with is enough */
#endif

static const struct { const char *name; uint8_t *value; } OPTIONS[] = {
    { "see_prune", &see_prune }, { "delta", &delta }, { "qtable", &qtable }, { "pvs", &pvs },
    { "aspiration", &aspiration }, { "nullmove", &nullmove }, { "killers", &killers },
    { "history", &history }, { "check_ext", &check_ext }, { "rfp", &rfp },
    { "futility", &futility }, { "lmr", &lmr },
#ifdef EVAL_CLASSIC
    { "lazy", &lazy },
#endif
};

bool search_set_option(const char *name, int value)
{
    if (value != 0 && value != 1) return false;
    for (size_t i = 0; i < sizeof OPTIONS / sizeof *OPTIONS; i++)
        if (!strcmp(name, OPTIONS[i].name)) {
            *OPTIONS[i].value = value;
            return true;
        }
    return false;
}

/* ---- transposition table ---- */

/* TT_ENTRIES entries of 8 bytes: 512 by default, 4 KB; 256; or 0, no table. The
 * low bits of the hash choose the entry; its neighbour, with the lowest bit changed, may
 * hold the position as well. With 1,536 entries, 12 KB, the lowest 9 bits choose a set of three.
 *
 *   0-2  hash bits 8 to 31
 *   3    bound in bits 6-7 (0 = empty), in bit 5 whether the search that stored it was an
 *        odd or an even one, depth in bits 0-4: 0 in quiescence, 31 for more
 *   4-5  move: the last to raise alpha, else the hash move the node began with
 *        (an upper bound keeps the old one), 0 when there was neither
 *   6-7  score; a mate counts from this node, not from the root
 *
 * Replacement: the entry of the pair, or of the three, that is worth least, always, but for entries of this
 * search that are deeper: they give way neither to quiescence, which stores most, nor to
 * the same position. An entry counts as this search's again two searches later, if nothing
 * has replaced it.
 *
 * False matches: index and stored bits cover all of the hash but its lowest bit, so two
 * positions are confused only when 31 bits agree. For an entry left by another
 * position the chance is at most 1 in 2^23 per look; at two looks per node of a
 * 3,300-node search, once in 1,200 searches. The score is then wrong, but the
 * move is always checked before it is played. */
#ifndef TT_ENTRIES
#define TT_ENTRIES 512
#endif
#if TT_ENTRIES != 0 && TT_ENTRIES != 256 && TT_ENTRIES != 512 && TT_ENTRIES != 1536
#error "TT_ENTRIES must be 0, 256, 512 or 1536"
#endif

enum { BOUND_UPPER = 0x40, BOUND_LOWER = 0x80, BOUND_EXACT = 0xC0, BOUND_DEPTH = 0x1F };

#define THIS_SEARCH 0x20
static uint8_t search_bit;          /* 0 or THIS_SEARCH, in turn */

typedef struct {
    uint8_t lock[3];
    uint8_t bound_depth;
    Move move;
    int16_t score;
} TableEntry;

#if TT_ENTRIES
static TableEntry table[TT_ENTRIES];
_Static_assert(sizeof table == 8 * TT_ENTRIES, "8 bytes an entry");
#endif

/* What an entry is worth keeping for: nothing when empty, and more from this search than
 * from the one before, then more the deeper it is. */
static uint8_t worth(const TableEntry *e)
{
    uint8_t depth = e->bound_depth & BOUND_DEPTH;

    if (!e->bound_depth) return 0;
    return 1 + depth + ((e->bound_depth & THIS_SEARCH) == search_bit ? THIS_SEARCH : 0);
}

#if TT_ENTRIES
static bool holds(const TableEntry *e, const uint8_t lock[3])
{
    return e->bound_depth && !memcmp(e->lock, lock, 3);
}
#endif

/* The entry that holds the current position, or else the one it should replace; *found
 * tells which. NULL when there is no table. */
static TableEntry *table_entry(uint32_t hash, uint8_t lock[3], bool *found)
{
#if TT_ENTRIES == 1536
    TableEntry *set = &table[3 * (hash & 511)], *e = &set[hash >> 9 & 1];

    lock[0] = hash >> 8;
    lock[1] = hash >> 16;
    lock[2] = hash >> 24;
    for (int i = 0; i < 3; i++) {
        *found = holds(&set[i], lock);
        if (*found) return &set[i];
    }
    for (int i = 0; i < 3; i++) if (worth(&set[i]) < worth(e)) e = &set[i];
    return e;
#elif TT_ENTRIES
    TableEntry *e = &table[hash & (TT_ENTRIES - 1)], *other = &table[(hash & (TT_ENTRIES - 1)) ^ 1];

    lock[0] = hash >> 8;
    lock[1] = hash >> 16;
    lock[2] = hash >> 24;
    *found = holds(e, lock);
    if (*found) return e;
    *found = holds(other, lock);
    return *found || worth(other) < worth(e) ? other : e;
#else
    (void)hash;
    (void)lock;
    *found = false;
    return NULL;
#endif
}

static void table_store(uint32_t hash, uint8_t ply, uint8_t depth, uint8_t bound, Move move,
                        int16_t score)
{
    bool found;
    uint8_t lock[3];
    TableEntry *e = table_entry(hash, lock, &found);

    if (!e) return;
    if (depth > BOUND_DEPTH) depth = BOUND_DEPTH;
    if ((found || !depth) && worth(e) > 1 + THIS_SEARCH + depth) return;
    if (score >= MATE_FOUND) score += ply;
    else if (score <= -MATE_FOUND) score -= ply;
    memcpy(e->lock, lock, 3);
    e->bound_depth = bound | search_bit | depth;
    e->move = move;
    e->score = score;
}

/* ---- history ---- */

/* How often a quiet move refuted a node, deep nodes counting more. By piece type
 * less one, then by destination with the side in bit 3. */
static uint8_t refuted[6][128];

static uint8_t *refuted_by(const Position *p, Move m)
{
    uint8_t piece = p->board[move_from(m)];

    return &refuted[PIECE_TYPE(piece) - 1][move_to(m) | (piece & 8)];
}

static void halve_history(void)
{
    for (uint8_t type = 0; type < 6; type++)
        for (uint8_t i = 0; i < 128; i++) refuted[type][i] >>= 1;
}

static void add_history(const Position *p, Move m, uint8_t depth)
{
    static const uint8_t BONUS[8] = { 0, 1, 4, 9, 16, 25, 36, 49 };     /* depth squared */
    uint8_t *entry = refuted_by(p, m), bonus = BONUS[depth < 8 ? depth : 7];

    if (*entry > 255 - bonus) halve_history();
    *entry += bonus;
}

void search_clear(void)
{
#if TT_ENTRIES
    memset(table, 0, sizeof table);
#endif
    memset(refuted, 0, sizeof refuted);
    search_bit = 0;
    eval_clear();
}

/* ---- search state ---- */

enum { PASS, HASH_MOVE, MAKE_CAPTURES, CAPTURES, KILLER_1, KILLER_2, MAKE_QUIETS, KNOWN_QUIETS,
       QUIETS, LOSING_CAPTURES };

/* One node per ply on the current line. */
static struct {
    int16_t alpha[MAX_PLY], beta[MAX_PLY];
    int16_t best[MAX_PLY];           /* -INFINITE until something has a score */
    Move best_move[MAX_PLY];         /* last to raise alpha; until then the hash move */
    Move hash_move[MAX_PLY];
    Move move[MAX_PLY];              /* being searched, 0 for a pass */
    Move killer[2][MAX_PLY];         /* the last two that refuted a node here, newest first */
    /* The node's part of the move storage: losing captures from start to
     * losing, moves not yet tried from there to end. */
    uint16_t start[MAX_PLY], losing[MAX_PLY], end[MAX_PLY];
    uint8_t depth[MAX_PLY];          /* 0 in quiescence */
    uint8_t stage[MAX_PLY];
    bool checked[MAX_PLY];
    bool raised[MAX_PLY];            /* alpha was raised here */
    bool narrow[MAX_PLY];            /* the move being searched has a window of 1 */
    uint8_t reduced[MAX_PLY];        /* by how many plies less the move being searched is */
    uint8_t tried[MAX_PLY];          /* moves searched */
    bool futile[MAX_PLY];            /* quiet moves are left out */
} node;

#define MOST_MOVES_EVER 321     /* nine queens, two each of the others, a king */

/* Move storage, shared by all plies. A node's moves follow its parent's. Moves
 * are taken from the end where possible, which frees room for the children. It
 * must at least hold the root's. */
#ifdef EVAL_CLASSIC
#define USUAL_MOVES 431     /* the evaluation needs the room of the others */
#else
#define USUAL_MOVES 448
#endif
#ifndef STORAGE_MOVES
#define STORAGE_MOVES USUAL_MOVES
#endif
#if STORAGE_MOVES < MOST_MOVES_EVER
#error "STORAGE_MOVES must be at least 321"
#endif

static Move storage[STORAGE_MOVES];

/* Of the current search. 6502 size: 2 + 9 + 9 bytes; with search_bit, and what deepen()
 * keeps while iterate() runs, 27. */
static Position *pos;
static Limits limits;
static uint32_t usual_nodes;       /* limits.nodes changes during a search with uneven time */
static Result result;

_Static_assert(sizeof(Position) + sizeof node + sizeof storage + sizeof refuted + 27 <= 4096,
               "working memory has 4 KB");

/* The most pseudo-legal moves a piece can have, by type. A pawn has 4, or 12
 * one step from promotion. A king that can castle has at most 5 steps. */
static const uint8_t MOST_MOVES[7] = { 0, 4, 8, 13, 14, 27, 8 };
#define MOST_PAWN_MOVES 12

/* The bound for the piece of the side to move that stands on sq. */
static uint8_t most_moves(uint8_t sq, uint8_t type)
{
    uint8_t seventh = pos->side == WHITE ? 0x60 : 0x10;

    return type == PAWN && (sq & 0x70) == seventh ? MOST_PAWN_MOVES : MOST_MOVES[type];
}

/* Is there room from start on for every move of this position, whatever they
 * are? Decided before any is written, so the storage cannot overrun. */
static bool has_room(uint16_t start)
{
    uint16_t most = 0;

    if (STORAGE_MOVES - start >= MOST_MOVES_EVER) return true;
    for (uint8_t i = 0; i < 16; i++) {
        uint8_t sq = pos->list_sq[pos->side][i];
        if (sq != NONE) most += most_moves(sq, PIECE_TYPE(pos->list_piece[pos->side][i]));
    }
    return STORAGE_MOVES - start >= most;
}

/* ---- move order ---- */

/* The move's captured piece first, counting a new queen as one more; then the
 * least valuable attacker. */
static uint8_t capture_key(Move m)
{
    uint8_t to = move_to(m), attacker = PIECE_TYPE(pos->board[move_from(m)]);
    uint8_t gain = PIECE_TYPE(pos->board[to]);

    if (attacker == PAWN) {
        if (to == pos->ep) gain = PAWN;
        else if (((to & 0x70) == 0x00 || (to & 0x70) == 0x70) && move_promotion(m) == QUEEN)
            gain += QUEEN;
    }
    return gain << 3 | (KING - attacker);
}

/* Removes and returns the untried capture with the highest key, the first of
 * equals. The last capture fills the gap. */
static Move take_best_capture(uint8_t ply)
{
    uint16_t best = node.losing[ply], end = --node.end[ply];
    uint8_t best_key = capture_key(storage[best]);
    Move m;

    for (uint16_t i = best + 1; i <= end; i++) {
        uint8_t key = capture_key(storage[i]);
        if (key > best_key) {
            best = i;
            best_key = key;
        }
    }
    m = storage[best];
    storage[best] = storage[end];
    return m;
}

/* The most that taking a piece raises the evaluation, by its type: nine times in ten
 * its removal changed the evaluation by at most 50 less. 0 is a promotion to less than a
 * queen that takes nothing. */
#ifdef EVAL_CLASSIC
static const int16_t DELTA[QUEEN] = { 72, 172, 452, 502, 702 };        /* tuned by games, docs/CLASSIC-DESIGN.md, stage 4 */
#else
static const int16_t DELTA[QUEEN] = { 100, 200, 480, 530, 730 };
#endif

/* Can this capture in quiescence, the best one left, not reach alpha? The others win no
 * more, so the node can end; its score is the most they could have reached. It counts from
 * the best score so far, so once a capture has raised alpha nothing more is left out.
 * Queens and promotions to a queen, whose gain is a queen's or more, are always tried, and
 * so is taking the last piece besides the king: evaluate() then judges in another way. */
static bool wins_too_little(uint8_t ply, Move m)
{
    uint8_t gain = capture_key(m) >> 3;
    int16_t most;

    if (gain >= QUEEN || pos->others[pos->side ^ 1] == 1) return false;
    most = node.best[ply] + DELTA[gain];
    if (most > node.alpha[ply]) return false;
    node.best[ply] = most;
    return true;
}

/* Moves the untried quiet move with the most history to the end, the last of
 * equals. False when none has any. */
static bool find_best_quiet(uint8_t ply)
{
    uint16_t last = node.end[ply] - 1, best = last;
    uint8_t best_key = 0;
    Move m;

    for (uint16_t i = node.end[ply]; i-- > node.losing[ply]; ) {
        uint8_t key = *refuted_by(pos, storage[i]);
        if (key > best_key) {
            best = i;
            best_key = key;
        }
    }
    m = storage[best];
    storage[best] = storage[last];
    storage[last] = m;
    return best_key;
}

/* Would gen_quiets, not gen_captures, make this pseudo-legal move? */
static bool is_quiet(Move m)
{
    uint8_t to = move_to(m);

    if (pos->board[to] != EMPTY) return false;
    return PIECE_TYPE(pos->board[move_from(m)]) != PAWN
        || (to != pos->ep && (to & 0x70) != 0x00 && (to & 0x70) != 0x70);
}

/* Leaves out the quiet moves of a futile node, once it is known to have a legal move:
 * with none it would be mate or stalemate. Its score is one no better than alpha. */
static void leave_out_quiets(uint8_t ply)
{
    if (node.best[ply] < node.alpha[ply]) node.best[ply] = node.alpha[ply];
    node.end[ply] = node.losing[ply];
    node.stage[ply] = LOSING_CAPTURES;
}

/* The next legal move to try, or 0 after the last: hash move, captures that
 * lose nothing, killers, quiet moves with history, the others from the last
 * generated to the first, losing captures. Unless in check, quiescence leaves
 * out the quiet moves, with see_prune the losing captures, and with delta those that
 * win too little. A futile node, never in check, leaves out the quiet moves too. */
static Move next_move(void)
{
    uint8_t ply = pos->ply;
    bool checked = node.checked[ply];
    Move m;

    for (;;) {
        switch (node.stage[ply]) {
        case HASH_MOVE:
            node.stage[ply] = MAKE_CAPTURES;
            m = node.hash_move[ply];
            if (m && move_pseudo_legal(pos, m) && move_legal_if(pos, m, checked)) return m;
            break;

        case MAKE_CAPTURES:
            node.stage[ply] = CAPTURES;
            node.end[ply] += gen_captures(pos, storage + node.end[ply]);
            break;

        case CAPTURES:
            if (node.end[ply] == node.losing[ply]) {
                node.stage[ply] = node.depth[ply] || checked ? KILLER_1 : LOSING_CAPTURES;
                break;
            }
            m = take_best_capture(ply);
            if (delta && !node.depth[ply] && !checked && wins_too_little(ply, m)) return 0;
            if (m == node.hash_move[ply] || !move_legal_if(pos, m, checked)) break;
            if (exchange_sign(pos, m) >= 0) return m;
            if (see_prune && !node.depth[ply] && !checked) break;
            storage[node.end[ply]++] = storage[node.losing[ply]];
            storage[node.losing[ply]++] = m;
            break;

        case KILLER_1:
        case KILLER_2:
            m = node.killer[node.stage[ply]++ - KILLER_1][ply];
            if (m && m != node.hash_move[ply] && move_pseudo_legal(pos, m) && is_quiet(m)
                && move_legal_if(pos, m, checked)) {
                if (!node.futile[ply]) return m;
                leave_out_quiets(ply);
            }
            break;

        case MAKE_QUIETS:
            if (node.futile[ply] && node.best[ply] != -INFINITE) {
                leave_out_quiets(ply);
                break;
            }
            /* A futile node needs any one of them: no order. */
            node.stage[ply] = history && !node.futile[ply] ? KNOWN_QUIETS : QUIETS;
            node.end[ply] += gen_quiets(pos, storage + node.end[ply]);
            break;

        case KNOWN_QUIETS:
            if (node.end[ply] == node.losing[ply] || !find_best_quiet(ply))
                node.stage[ply] = QUIETS;
            /* fall through */
        case QUIETS:
            if (node.end[ply] == node.losing[ply]) {
                node.stage[ply] = LOSING_CAPTURES;
                break;
            }
            m = storage[--node.end[ply]];
            if (m != node.hash_move[ply] && m != node.killer[0][ply] && m != node.killer[1][ply]
                && move_legal_if(pos, m, checked)) {
                if (!node.futile[ply]) return m;
                leave_out_quiets(ply);
            }
            break;

        default:    /* LOSING_CAPTURES, known to be legal and not the hash move */
            if (node.start[ply] == node.end[ply]) return 0;
            return storage[node.start[ply]++];
        }
    }
}

/* ---- evaluation ---- */

/* Can these pieces force mate on a bare king? Not a lone knight or bishop, two
 * knights, or bishops that all stand on one colour. A pawn may yet promote. */
static bool can_mate(uint8_t side)
{
    uint8_t knights = 0, bishops[2] = { 0, 0 };

    for (uint8_t i = 1; i < 16; i++) {
        uint8_t sq = pos->list_sq[side][i], type = PIECE_TYPE(pos->list_piece[side][i]);
        if (sq == NONE) continue;
        if (type == KNIGHT) knights++;
        else if (type == BISHOP) bishops[(sq ^ sq >> 4) & 1]++;
        else return true;
    }
    if (bishops[0] && bishops[1]) return true;
    return knights > (bishops[0] || bishops[1] ? 0 : 2);
}

static uint8_t apart(uint8_t a, uint8_t b) { return a > b ? a - b : b - a; }

/* How far the bare king has been driven from the centre, 64 a step, and how near the
 * other king is, 32 a step: 0 to DRIVE_MOST. */
#define DRIVE_MOST 768

static int16_t drive(uint8_t king, uint8_t bare)
{
    static const uint8_t OFF_CENTRE[8] = { 3, 2, 1, 0, 0, 1, 2, 3 };    /* by file or rank */
    uint8_t off = OFF_CENTRE[bare & 7] + OFF_CENTRE[bare >> 4];
    uint8_t near = 14 - apart(king & 7, bare & 7) - apart(king >> 4, bare >> 4);

    return (off << 6) + (near << 5);
}

/* eval(), and against a bare king what it has not learnt: how to win, and with what. */
static int16_t evaluate(void)
{
    uint8_t strong;
    int16_t score, driven;

    if (pos->others[WHITE] && pos->others[BLACK]) return eval_keep(pos);
    strong = pos->others[WHITE] ? WHITE : BLACK;
    score = eval_keep(pos);
    if (!can_mate(strong)) return 0;
    driven = drive(pos->list_sq[strong][0], pos->list_sq[strong ^ 1][0]);
    if (pos->side == strong) {
        if (score > 10000 - DRIVE_MOST) score = 10000 - DRIVE_MOST;
        return score + driven;
    }
    if (score < DRIVE_MOST - 10000) score = DRIVE_MOST - 10000;
    return score - driven;
}

/* evaluate() for a node with this depth and window, or an estimate that is as good there. The node only asks on which side
 * of beta the score is, and near the leaves of beta and a MARGIN more or less. An estimate 60 away from all of these
 * is enough. Between two of them it is not used, for simplicity. */
static int16_t evaluate_near(uint8_t depth, int16_t alpha, int16_t beta)
{
#ifdef EVAL_CLASSIC
    static const uint16_t BELOW[4] = { 60, 125, 253, 60 }, SPAN[4] = { 120, 250, 506, 455 };

    if (lazy && alpha + 1 == beta && pos->others[WHITE] && pos->others[BLACK]) {
        int16_t score = eval_estimate(pos);
        int above;
        if (depth > 3) depth = 0;
        above = score - beta + BELOW[depth];
        if (above < 0 || above >= SPAN[depth]) return score;
    }
#else
    (void)depth, (void)alpha, (void)beta;
#endif
    return evaluate();
}

/* ---- nodes ---- */

static bool has_piece(void)
{
    for (uint8_t i = 1; i < 16; i++)        /* slot 0 is the king */
        if (pos->list_sq[pos->side][i] != NONE
            && PIECE_TYPE(pos->list_piece[pos->side][i]) != PAWN) return true;
    return false;
}

/* Can no line from here come to 100 half-moves? The evaluation decides nothing where
 * one can. Checks cost no depth, so only MAX_PLY bounds a line. */
static bool fifty_out_of_reach(void)
{
    return pos->halfmove + MAX_PLY - pos->ply < 100;
}

/* May the side to move try to pass? A pass that keeps the score at beta stands for
 * a good move, but with only pawns left having to move may be what loses. */
static bool may_pass(uint8_t depth, int16_t beta, int16_t static_eval)
{
    return nullmove && depth >= 2 && node.move[pos->ply - 1] && static_eval >= beta && has_piece();
}

/* How far the evaluation must be above beta to end a node, and below alpha to leave
 * out its quiet moves, by depth: about a pawn (76 with many pieces, 146 with few)
 * for every ply that is not searched. */
#ifdef EVAL_CLASSIC
static const int16_t MARGIN[4] = { 0, 65, 193, 335 };                   /* tuned by games, as DELTA */
#else
static const int16_t MARGIN[4] = { 0, 100, 200, 300 };
#endif

/* A side this far ahead needs its quiet moves even when they cannot reach alpha: they
 * may be what mates, and no evaluation says so. */
#define WINNING 1000

/* Moves to search at full depth before the others are reduced. */
#define LMR_MOVES 4

/* Is the move just taken from next_move and counted in tried so unlikely to be the best
 * that a shallower search may refute it? A quiet one without history, after some others. */
static bool may_reduce(uint8_t ply)
{
    return lmr && node.depth[ply] >= 3 && node.stage[ply] == QUIETS
        && node.tried[ply] > LMR_MOVES && !node.checked[ply] && fifty_out_of_reach();
}

/* By how many plies, leaving one at least. Classic takes more in deep nodes, and more again for the last
 * moves there, by matches against itself. */
static uint8_t reduction(uint8_t ply)
{
#ifdef EVAL_CLASSIC
    return 1 + (node.depth[ply] >= 4) + (node.depth[ply] >= 6 && node.tried[ply] > 12);
#else
    (void)ply;
    return 1;
#endif
}

/* Begins the node for the current position. True when its score is known
 * without trying a move; it is then in *score. */
static bool open_node(uint8_t depth, bool checked, int16_t alpha, int16_t beta, int16_t *score)
{
    uint8_t ply = pos->ply;
    uint16_t start = ply ? node.end[ply - 1] : 0;
    Move hash_move = 0;
    int16_t best = -INFINITE;
    bool pass = false, futile = false;

    if (ply) {
        if (pos_is_repetition(pos) || (pos->halfmove >= 100 && !checked)) {
            *score = 0;
            return true;
        }
        /* At the end of the undo stack or of the move storage, take the
         * evaluation, or a draw at 100 half-moves: that a check there may be
         * mate is left untested. */
        if (ply == MAX_PLY || !has_room(start)) {
            if (ply < MAX_PLY) search_no_room++;
            *score = pos->halfmove >= 100 ? 0 : evaluate();
            return true;
        }
    }

    if (depth || qtable) {
        bool found;
        uint8_t lock[3];
        const TableEntry *e = table_entry(pos->hash, lock, &found);
        if (found) {
            hash_move = e->move;
            if (!depth && !checked && is_quiet(hash_move)) hash_move = 0;
            /* At 100 half-moves only mate or a draw is left; iterate() decides. */
            if (ply && pos->halfmove < 100 && (e->bound_depth & BOUND_DEPTH) >= depth) {
                uint8_t bound = e->bound_depth & BOUND_EXACT;
                int16_t s = e->score;
                if (s >= MATE_FOUND) s -= ply;
                else if (s <= -MATE_FOUND) s += ply;
                if (bound == BOUND_EXACT || (bound == BOUND_LOWER ? s >= beta : s <= alpha)) {
                    *score = s;
                    return true;
                }
            }
        }
    }
    if (depth) {
        if (!ply && result.best) hash_move = result.best;    /* whatever the table kept */
        if (ply && !checked && fifty_out_of_reach()) {
            int16_t static_eval = evaluate_near(depth, alpha, beta);
            if (rfp && depth <= 3 && static_eval - MARGIN[depth] >= beta) {
                *score = static_eval - MARGIN[depth];
                return true;
            }
            pass = may_pass(depth, beta, static_eval);
            futile = futility && depth <= 2 && static_eval < WINNING
                && static_eval + MARGIN[depth] <= alpha;
        }
    } else if (!checked) {
        best = evaluate_near(0, alpha, beta);
        if (best >= beta) {
            *score = best;
            return true;
        }
        if (best > alpha) alpha = best;
    }

    node.alpha[ply] = alpha;
    node.beta[ply] = beta;
    node.best[ply] = best;
    node.best_move[ply] = node.hash_move[ply] = hash_move;
    node.start[ply] = node.losing[ply] = node.end[ply] = start;
    node.depth[ply] = depth;
    node.stage[ply] = pass ? PASS : hash_move ? HASH_MOVE : MAKE_CAPTURES;
    node.futile[ply] = futile;
    node.checked[ply] = checked;
    node.raised[ply] = false;
    node.tried[ply] = 0;
    return false;
}

/* Ends the current node and returns its score. */
static int16_t close_node(void)
{
    uint8_t ply = pos->ply, bound = BOUND_UPPER;
    int16_t best = node.best[ply];

    if (best == -INFINITE) return node.checked[ply] ? ply - MATE_SCORE : 0;   /* no legal move */
    if (node.depth[ply] || qtable) {
        if (best >= node.beta[ply]) bound = BOUND_LOWER;
        else if (node.raised[ply]) bound = BOUND_EXACT;
        table_store(pos->hash, ply, node.depth[ply], bound, node.best_move[ply], best);
    }
    return best;
}

/* Takes the score of the move just searched. True when it refutes the node. */
static bool score_move(int16_t score)
{
    uint8_t ply = pos->ply;

    if (score > node.best[ply]) node.best[ply] = score;
    if (score <= node.alpha[ply]) return false;
    node.alpha[ply] = score;
    node.raised[ply] = true;
    node.best_move[ply] = node.move[ply];
    if (ply == 0) {
        result.best = node.move[0];
        result.score = score;
    }
    if (score < node.beta[ply]) return false;
    if (node.depth[ply] && is_quiet(node.move[ply])) {
        if (history) add_history(pos, node.move[ply], node.depth[ply]);
        if (killers && node.move[ply] != node.killer[0][ply]) {
            node.killer[1][ply] = node.killer[0][ply];
            node.killer[0][ply] = node.move[ply];
        }
    }
    return true;
}

/* Takes back the move being searched at the ply before. */
static void unmake(void)
{
    if (node.move[pos->ply - 1]) pos_unmake(pos);
    else pos_unmake_null(pos);
}

/* Counts a node about to be searched. False when a limit forbids it; the position
 * is then back at the root. */
static bool may_search(void)
{
    if ((limits.nodes && result.nodes == limits.nodes)
        || (limits.stop && limits.stop(limits.ctx))) {
        while (pos->ply) unmake();
        return false;
    }
    result.nodes++;
    return true;
}

/* Opens the node after the move just made at ply. */
static bool open_child(uint8_t ply, int16_t *score)
{
    int16_t beta = node.narrow[ply] ? node.alpha[ply] + 1 : node.beta[ply];
    uint8_t depth = node.depth[ply];
    bool checked = in_check(pos);

    if (checked) node.reduced[ply] = 0;
    if (depth && !(check_ext && checked)) depth--;
    depth -= node.reduced[ply];
    return open_node(depth, checked, -beta, -node.alpha[ply], score);
}

/* Searches the root to this depth in this window. False when a limit cut it short, or
 * there is nothing to search.
 *
 * The first root move is the best of the iteration before. Until its new score
 * is in, result keeps that iteration's; from then on result is the best so far.
 * That includes a move that beat the best in a narrow window and is being searched
 * again: when a limit ends the search there, it is returned without confirmation. */
static bool iterate(uint8_t depth, int16_t alpha, int16_t beta)
{
    int16_t score;
    bool scored = open_node(depth, in_check(pos), alpha, beta, &score);

    for (;;) {
        uint8_t ply = pos->ply;

        if (!scored && node.stage[ply] == PASS) {
            node.stage[ply] = HASH_MOVE;
            if (!may_search()) return false;
            node.move[ply] = 0;
            node.narrow[ply] = false;
            node.reduced[ply] = 0;
            pos_make_null(pos);
            scored = open_node(node.depth[ply] > 3 ? node.depth[ply] - 3 : 0, false,
                               -node.beta[ply], 1 - node.beta[ply], &score);
            continue;
        }
        if (!scored) {
            Move m = next_move();
            if (m == 0) {
                score = close_node();
                scored = true;
            } else if (ply && pos->halfmove >= 100) {
                score = 0;          /* in check but not mated */
                scored = true;
            } else {
                if (!result.best) result.best = m;      /* better than none */
                if (!may_search()) return false;
                node.move[ply] = m;
                node.tried[ply]++;
                node.reduced[ply] = may_reduce(ply) ? reduction(ply) : 0;
                /* The first move has nothing to compare with yet. */
                node.narrow[ply] = pvs && node.depth[ply] && node.best[ply] != -INFINITE;
                pos_make(pos, m);
                scored = open_child(ply, &score);
                continue;
            }
        }
        if (ply == 0) {
            if (result.best) return true;
            result.score = score;
            return false;
        }
        ply--;
        score = -score;
        if (node.reduced[ply] && score > node.alpha[ply]) {
            if (!may_search()) return false;
            node.reduced[ply] = 0;
            scored = open_child(ply, &score);
            continue;
        }
        if (node.narrow[ply] && score > node.alpha[ply] && score < node.beta[ply]) {
            /* Better than the best so far: search it again for its score. */
            if (ply == 0) {
                result.best = node.move[0];
                result.score = score;
            }
            if (!may_search()) return false;
            node.narrow[ply] = false;
            scored = open_child(ply, &score);
            continue;
        }
        unmake();
        if (ply == 0 && score <= node.alpha[0]) {
            /* If searched again, it lost what it had won: the best is the one before. */
            result.best = node.best_move[0];
            result.score = node.alpha[0];
        }
        if (node.move[ply]) scored = score_move(score);
        else {
            /* The score of a pass, a mate perhaps, is not that of a move. */
            scored = score >= node.beta[ply];
            if (scored) node.best[ply] = node.beta[ply];
        }
        if (scored) score = close_node();
    }
}

/* How far from the last score the root looks for the next. */
#ifdef EVAL_CLASSIC
#define ASPIRATION 46
#else
#define ASPIRATION 50
#endif

/* Searches the root to this depth, first in a window about the score of the depth before.
 * A score outside it is only a bound: that side is opened and the depth searched again.
 * False as for iterate. */
static bool deepen(uint8_t depth)
{
    int16_t last = result.score, alpha = -INFINITE, beta = INFINITE;

    if (aspiration && depth >= 3 && last < MATE_FOUND && last > -MATE_FOUND) {
        alpha = last - ASPIRATION;
        beta = last + ASPIRATION;
    }
    for (;;) {
        if (!iterate(depth, alpha, beta)) return false;
        if (result.score >= beta) beta = INFINITE;
        else if (result.score <= alpha) {
            alpha = -INFINITE;
            result.score = last;        /* until the first move has its own */
            if (limits.uneven) limits.nodes = 2 * usual_nodes;
        } else return true;
    }
}

/* With uneven time, after an iteration: is that enough? No sooner than after half the nodes, and then if
 * the best move has stayed for two iterations. When it has changed, or the score fell by over SCORE_DROP,
 * the search may go on in the next iteration until it has twice the usual nodes in all, as it may when an
 * iteration falls out of its window (deepen). */
#define SCORE_DROP 30
static bool is_enough(uint8_t depth, Move best, int16_t score, uint8_t *same)
{
    *same = result.best == best ? *same + 1 : 0;
    limits.nodes = usual_nodes;
    if (depth > 2 && (!*same || result.score < score - SCORE_DROP)) limits.nodes = 2 * usual_nodes;
    else if (*same >= 2 && result.nodes >= usual_nodes / 2) return true;
    return result.nodes >= limits.nodes;
}

void search(Position *p, const Limits *l, Result *r)
{
    uint8_t last = l->depth && l->depth < MAX_PLY ? l->depth : MAX_PLY, same = 0;

    pos = p;
    limits = *l;
    limits.uneven = limits.uneven && limits.nodes;      /* a share of no limit is no limit */
    usual_nodes = limits.nodes;
    memset(&result, 0, sizeof result);
    memset(node.killer, 0, sizeof node.killer);
    search_bit ^= THIS_SEARCH;
    halve_history();        /* what the search before learned counts, but less */
    eval_root(pos);
    result.score = evaluate();
    for (uint8_t depth = 1; depth <= last; depth++) {
        Move best = result.best;
        int16_t score = result.score;

        if (!deepen(depth)) break;
        result.depth = depth;
        if (limits.uneven && is_enough(depth, best, score, &same)) break;
    }
    *r = result;
}
