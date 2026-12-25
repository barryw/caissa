/* State of the network evaluation with a response curve for each unit. */
#ifndef EVAL_CURVE_H
#define EVAL_CURVE_H

#include <stdint.h>

#define EVAL_CURVE

typedef struct {
    int16_t sum[2][8];      /* the hidden layer as White, as Black sees the board */
    uint8_t flip[2];        /* 7 for a side that sees the files exchanged, else 0 */
} EvalState;

void eval_curve_root(struct Position *p);
#define eval_root eval_curve_root

#endif
