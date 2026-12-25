/* The gradient of fit_curve.py for one batch, from the few pieces on each board, in slices at a
 * time (dispatch, part of macOS). fit_curve.py builds and calls it. The batch is always cut
 * into the same slices, so the result does not depend on timing.
 *
 * net: w[768][8], b[8], f[8][KNOTS], c, one after the other, and out the derivatives in the same
 * order. A sum of 1 is 127 of the integers. The response of a unit goes through its KNOTS values in
 * straight lines, 16 integers apart: units 0 to 3 from -128 on, units 4 to 7 from 0 on, where
 * only the first 9 are used. It counts for the unit's own side and against the other. */
#include <dispatch/dispatch.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

enum { INPUTS = 768, RECORD_SIZE = 36, SLICES = 16, UNITS = 8, KNOTS = 17 };

typedef struct { float w[INPUTS][UNITS], b[UNITS], f[UNITS][KNOTS], c; } Net;

typedef struct {
    int count;
    const uint8_t *records;     /* as in dataset.py */
    const float *target;        /* by record, from the view of the side to move */
    const int64_t *chosen;      /* the records of the batch */
    const uint8_t *flip;        /* by place in the batch, bit 0: exchange the files */
    const uint8_t *view;        /* and bits 0, 1: White, Black sees them exchanged */
    float penalty;              /* by how far a sum is outside -128 to 127, in sums of 1 */
    const Net *net;
    struct { Net g; double loss; } part[SLICES];
} Batch;

static void run(void *batch, size_t number)
{
    Batch *t = batch;
    const Net *net = t->net;
    Net *g = &t->part[number].g;
    int first = t->count * number / SLICES, last = t->count * (number + 1) / SLICES;

    memset(&t->part[number], 0, sizeof t->part[number]);
    for (int i = first; i < last; i++) {
        const uint8_t *record = t->records + RECORD_SIZE * t->chosen[i];
        float target = t->target[t->chosen[i]], z = net->c, dz;
        int input[2][64], pieces = 0;
        float sum[2][UNITS], d[2][UNITS], slope[2][UNITS], beyond[2][UNITS];
        int knot[2][UNITS];

        for (int square = 0; square < 64; square++) {
            int code = record[square >> 1] >> 4 * (square & 1) & 15, kind = (code & 7) - 1;
            if (!code) continue;
            for (int side = 0; side < 2; side++) {
                int files = ((t->flip[i] & 1) ^ (t->view[i] >> side & 1)) ? 7 : 0;
                input[side][pieces] = (kind + (code >> 3 != side ? 6 : 0)) * 64
                                      + (square ^ files ^ (side ? 56 : 0));
            }
            pieces++;
        }
        for (int side = 0; side < 2; side++) {
            int sign = side == record[32] ? 1 : -1;
            memcpy(sum[side], net->b, sizeof net->b);
            for (int k = 0; k < pieces; k++)
                for (int j = 0; j < UNITS; j++) sum[side][j] += net->w[input[side][k]][j];
            for (int j = 0; j < UNITS; j++) {
                float at = sum[side][j] * 127 / 16 + (j < 4 ? 8 : 0), end = j < 4 ? 16 : 8;
                int inside = at > 0 && at < end;
                at = fminf(fmaxf(at, 0), end - 1e-3f);
                knot[side][j] = at;
                beyond[side][j] = at - knot[side][j];
                const float *f = net->f[j] + knot[side][j];
                slope[side][j] = inside ? sign * (f[1] - f[0]) * 127 / 16 : 0;
                z += sign * (f[0] + beyond[side][j] * (f[1] - f[0]));
            }
        }
        dz = 1 / (1 + expf(-z)) - target;
        t->part[number].loss += (z > 0 ? z + log1pf(expf(-z)) : log1pf(expf(z))) - target * z;
        g->c += dz;
        for (int side = 0; side < 2; side++) {
            int sign = side == record[32] ? 1 : -1;
            for (int j = 0; j < UNITS; j++) {
                float s = sum[side][j];
                float *f = g->f[j] + knot[side][j];
                d[side][j] = dz * slope[side][j] + (s > 1 ? t->penalty : s < -128 / 127.f ? -t->penalty : 0);
                g->b[j] += d[side][j];
                f[0] += sign * dz * (1 - beyond[side][j]);
                f[1] += sign * dz * beyond[side][j];
            }
            for (int k = 0; k < pieces; k++)
                for (int j = 0; j < UNITS; j++) g->w[input[side][k]][j] += d[side][j];
        }
    }
}

/* Returns the mean loss, without the penalty. */
double gradient(int count, const uint8_t *records, const float *target, const int64_t *chosen,
                const uint8_t *flip, const uint8_t *view, float penalty, const float *net, float *out)
{
    static Batch t;
    double loss = 0;

    t.count = count, t.records = records, t.target = target, t.chosen = chosen;
    t.flip = flip, t.view = view, t.penalty = penalty, t.net = (const Net *)net;
    dispatch_apply_f(SLICES, DISPATCH_APPLY_AUTO, &t, run);
    memset(out, 0, sizeof(Net));
    for (int s = 0; s < SLICES; s++) {
        const float *part = (const float *)&t.part[s].g;
        for (size_t i = 0; i < sizeof(Net) / sizeof(float); i++) out[i] += part[i] / count;
        loss += t.part[s].loss;
    }
    return loss / count;
}
