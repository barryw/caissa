/* The gradient of fit_net.py for one batch: what its loss_and_gradient computes from dense
 * inputs, from the few pieces on each board, in 8 slices at a time (dispatch, part
 * of macOS). fit_net.py builds and calls it.
 * The batch is always cut into the same slices, so the result does not depend on timing. */
#include <dispatch/dispatch.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

enum { INPUTS = 768, RECORD_SIZE = 36, SLICES = 8, MOST = 16 };

typedef struct {
    int hidden, count;
    const uint8_t *records;     /* as in dataset.py */
    const float *target;        /* by record, from the view of the side to move */
    const int64_t *chosen;      /* the records of the batch */
    const uint8_t *flip;        /* by place in the batch: 1 to flip it left to right */
    const float *v, *c;
    float both[INPUTS][2 * MOST];       /* White's view of an input, then Black's */
    const float *b;
    struct { float w[INPUTS][2 * MOST], b[MOST], v[2 * MOST], c; } part[SLICES];
} Batch;

static int mirror(int input) { return (input < 384 ? input + 384 : input - 384) ^ 56; }

static inline void slice(Batch *t, size_t number, const int hidden)
{
    int first = t->count * number / SLICES, last = t->count * (number + 1) / SLICES;
    float *gw = t->part[number].w[0], *gb = t->part[number].b, *gv = t->part[number].v, gc = 0;

    memset(&t->part[number], 0, sizeof t->part[number]);
    for (int i = first; i < last; i++) {
        const uint8_t *record = t->records + RECORD_SIZE * t->chosen[i];
        int input[64], pieces = 0, own = record[32] ? hidden : 0;
        float sum[2 * MOST], z = *t->c, dz, d[2 * MOST];

        for (int square = 0; square < 64; square++) {
            int code = record[square >> 1] >> 4 * (square & 1) & 15;
            if (code) input[pieces++] = ((code & 7) - 1 + (code & 8 ? 6 : 0)) * 64
                                        + (t->flip[i] ? square ^ 7 : square);
        }
        for (int j = 0; j < 2 * hidden; j++) sum[j] = t->b[j % hidden];
        for (int k = 0; k < pieces; k++) {
            const float *w = t->both[input[k]];
            for (int j = 0; j < 2 * hidden; j++) sum[j] += w[j];
        }
        /* j ^ own: the side to move comes first in v. */
        for (int j = 0; j < 2 * hidden; j++) z += fminf(fmaxf(sum[j], 0), 1) * t->v[j ^ own];
        dz = 1 / (1 + expf(-z)) - t->target[t->chosen[i]];
        for (int j = 0; j < 2 * hidden; j++) {
            d[j] = sum[j] > 0 && sum[j] < 1 ? dz * t->v[j ^ own] : 0;
            gv[j ^ own] += dz * fminf(fmaxf(sum[j], 0), 1);
            gb[j % hidden] += d[j];
        }
        gc += dz;
        for (int k = 0; k < pieces; k++) {
            float *g = gw + 2 * MOST * input[k];
            for (int j = 0; j < 2 * hidden; j++) g[j] += d[j];
        }
    }
    t->part[number].c = gc;
}

static void run(void *batch, size_t number)
{
    Batch *t = batch;

    if (t->hidden == 8) slice(t, number, 8);
    else slice(t, number, 16);
}

/* hidden is 8 or 16. w[768][hidden], b[hidden], v[2 * hidden] and c lie one after the other in
 * net, and so do their derivatives in out. */
void gradient(int hidden, int count, const uint8_t *records, const float *target,
              const int64_t *chosen, const uint8_t *flip, const float *net, float *out)
{
    static Batch t;
    const int in = INPUTS * hidden;

    t.hidden = hidden, t.count = count, t.records = records, t.target = target;
    t.chosen = chosen, t.flip = flip;
    t.b = net + in, t.v = t.b + hidden, t.c = t.v + 2 * hidden;
    for (int i = 0; i < INPUTS; i++) {
        memcpy(t.both[i], net + i * hidden, hidden * sizeof *net);
        memcpy(t.both[i] + hidden, net + mirror(i) * hidden, hidden * sizeof *net);
    }
    dispatch_apply_f(SLICES, DISPATCH_APPLY_AUTO, &t, run);

    memset(out, 0, (in + 3 * hidden + 1) * sizeof *out);
    for (int s = 0; s < SLICES; s++) {
        for (int i = 0; i < INPUTS; i++)
            for (int j = 0; j < hidden; j++) {
                out[i * hidden + j] += t.part[s].w[i][j];
                out[mirror(i) * hidden + j] += t.part[s].w[i][hidden + j];
            }
        for (int j = 0; j < hidden; j++) out[in + j] += t.part[s].b[j];
        for (int j = 0; j < 2 * hidden; j++) out[in + hidden + j] += t.part[s].v[j];
        out[in + 3 * hidden] += t.part[s].c;
    }
    for (int i = 0; i < in + 3 * hidden + 1; i++) out[i] /= count;
}
