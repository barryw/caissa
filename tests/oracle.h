/* Shared by the C tests: checks, positions, and a move generator that is slow
 * and shares no code with the model, so it can serve as its oracle. */
#ifndef ORACLE_H
#define ORACLE_H

#include "position.h"

#include <ctype.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond) do { if (!(cond)) { \
    fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #cond); \
    exit(1); } } while (0)

#define START "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"

static const struct { const char *fen; int depth; long nodes; } PERFT[] = {
    { START, 3, 8902 },
    { "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1", 3, 97862 },
    { "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1", 4, 43238 },
    { "r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1", 3, 9467 },
    { "rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8", 3, 62379 },
    { "n1n5/PPPk4/8/8/8/8/4Kppp/5N1N b - - 0 1", 3, 9483 },
};
enum { N_PERFT = sizeof PERFT / sizeof *PERFT };

/* ---- slow legal move generator ---- */

static inline int sign(int x) { return (x > 0) - (x < 0); }

/* Could the piece on f move to t by geometry alone? Attack only: no pawn pushes. */
static inline bool attacks(const uint8_t *b, int f, int t)
{
    int df = (t & 7) - (f & 7), dr = (t >> 4) - (f >> 4);
    int af = abs(df), ar = abs(dr), piece = b[f];
    bool line = af == 0 || ar == 0, diag = af == ar;

    if (f == t) return false;
    switch (piece & 7) {
    case PAWN:   return af == 1 && dr == (piece & 8 ? -1 : 1);
    case KNIGHT: return af * ar == 2;
    case KING:   return af <= 1 && ar <= 1;
    case BISHOP: if (!diag) return false; break;
    case ROOK:   if (!line) return false; break;
    case QUEEN:  if (!diag && !line) return false; break;
    default:     return false;
    }
    int step = sign(dr) * 16 + sign(df);
    for (int s = f + step; s != t; s += step)
        if (b[s]) return false;
    return true;
}

static inline bool attacked_by(const uint8_t *b, int sq, int side)
{
    for (int f = 0; f < 128; f++)
        if (!(f & 0x88) && b[f] && b[f] >> 3 == side && attacks(b, f, sq)) return true;
    return false;
}

static inline bool king_attacked(const uint8_t *b, int side)
{
    int k = 0;
    while (k < 128 && b[k] != (KING | side << 3)) k++;
    CHECK(k < 128);
    return attacked_by(b, k, side ^ 1);
}

static inline bool pseudo(const Position *p, int f, int t)
{
    const uint8_t *b = p->board;
    int us = p->side, home = us ? 0x70 : 0;

    if (b[t] && b[t] >> 3 == us) return false;
    if ((b[f] & 7) == PAWN) {
        int up = us ? -16 : 16;
        if (t == f + up) return !b[t];
        if (t == f + 2 * up) return f >> 4 == (us ? 6 : 1) && !b[t] && !b[f + up];
        return attacks(b, f, t) && (b[t] || t == p->ep);
    }
    if ((b[f] & 7) == KING && f == home + 4 && (t == home + 6 || t == home + 2)) {
        bool shortside = t == home + 6;
        int right = (shortside ? 1 : 2) << (2 * us);
        if (!(p->castle & right) || b[t] || b[(f + t) / 2]) return false;
        if (!shortside && b[home + 1]) return false;
        return !attacked_by(b, f, us ^ 1) && !attacked_by(b, (f + t) / 2, us ^ 1);
    }
    return attacks(b, f, t);
}

/* The struct agrees with itself, and the running hash with a full recompute. */
static inline void check_consistent(const Position *p)
{
    int on_board = 0, listed = 0;

    CHECK(p->hash == pos_compute_hash(p));
    for (int sq = 0; sq < 128; sq++) {
        if (!p->board[sq]) { CHECK(p->slot[sq] == NONE); continue; }
        CHECK(!OFF_BOARD(sq) && p->slot[sq] < 16);
        int side = PIECE_SIDE(p->board[sq]);
        CHECK(p->list_sq[side][p->slot[sq]] == sq);
        CHECK(p->list_piece[side][p->slot[sq]] == p->board[sq]);
        on_board++;
    }
    for (int side = 0; side < 2; side++) {
        CHECK(p->list_piece[side][0] == (KING | side << 3) && p->list_sq[side][0] != NONE);
        int others = 0;
        for (int i = 1; i < 16; i++) others += p->list_sq[side][i] != NONE;
        CHECK(p->others[side] == others);
        listed += 1 + others;
    }
    CHECK(on_board == listed);
}

/* Live state is every byte before the undo arrays (eval state included), plus
 * undo and history entries below the current ply. */
static inline void check_same(const Position *a, const Position *b)
{
    CHECK(!memcmp(a, b, offsetof(Position, undo_from)));
    const uint8_t *ua = a->undo_from, *ub = b->undo_from;
    for (int i = 0; i < 9; i++) CHECK(!memcmp(ua + i * MAX_PLY, ub + i * MAX_PLY, a->ply));
    CHECK(!memcmp(a->history, b->history, (size_t)(a->game_history + a->ply) * 4));
}

/* Makes and unmakes every pseudo-legal move, checking each. */
static inline int legal_moves(Position *p, Move *out)
{
    static const uint8_t PROMOTIONS[] = { QUEEN, ROOK, BISHOP, KNIGHT };
    int n = 0, us = p->side;
    Position before;

    memcpy(&before, p, sizeof before);
    for (int f = 0; f < 128; f++) {
        if ((f & 0x88) || !p->board[f] || p->board[f] >> 3 != us) continue;
        for (int t = 0; t < 128; t++) {
            if ((t & 0x88) || !pseudo(p, f, t)) continue;
            bool promotes = (p->board[f] & 7) == PAWN && (t >> 4 == 0 || t >> 4 == 7);
            for (int i = 0; i < (promotes ? 4 : 1); i++) {
                Move m = move_new(f, t, promotes ? PROMOTIONS[i] : EMPTY);
                pos_make(p, m);
                check_consistent(p);
                bool legal = !king_attacked(p->board, us);
                pos_unmake(p);
                check_same(p, &before);
                if (legal) out[n++] = m;
            }
        }
    }
    return n;
}

/* ---- helpers ---- */

static inline Position from_fen(const char *fen)
{
    Position p;
    if (!pos_from_fen(&p, fen)) { fprintf(stderr, "rejected: %s\n", fen); exit(1); }
    check_consistent(&p);
    return p;
}

/* The same position with the colours swapped and the board flipped. */
static inline void mirror_fen(const char *fen, char out[96])
{
    char board[72], side, castle[5], ep[3], clocks[16], rows[8][9];
    int r = 0, f = 0, used = 0;

    CHECK(sscanf(fen, "%71s %c %4s %2s %15[0-9 ]", board, &side, castle, ep, clocks) == 5);
    for (const char *s = board; *s; s++) {
        if (*s == '/') { rows[r++][f] = '\0'; f = 0; continue; }
        rows[r][f++] = isupper((unsigned char)*s) ? tolower((unsigned char)*s)
                                                  : toupper((unsigned char)*s);
    }
    rows[r][f] = '\0';
    CHECK(r == 7);
    for (; r >= 0; r--) used += snprintf(out + used, 96 - used, "%s%s", rows[r], r ? "/" : " ");
    for (char *s = castle; *s; s++)
        *s = isupper((unsigned char)*s) ? tolower((unsigned char)*s) : toupper((unsigned char)*s);
    if (ep[0] != '-') ep[1] = '1' + '8' - ep[1];
    snprintf(out + used, 96 - used, "%c %s %s %s", side == 'w' ? 'b' : 'w', castle, ep, clocks);
}

static uint32_t seed = 20261222;
static inline uint32_t rnd(uint32_t n)
{
    seed = seed * 1103515245u + 12345u;
    return (seed >> 16) % n;
}

#endif
