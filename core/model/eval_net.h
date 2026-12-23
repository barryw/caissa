/* State of the network evaluation. NET_HIDDEN, 8 or 16, and NET_WEIGHTS, the
 * header with the weights, come from the Makefile. */
#ifndef EVAL_NET_H
#define EVAL_NET_H

#include <stdint.h>

#define EVAL_NET

typedef struct {
    int16_t sum[2][NET_HIDDEN];     /* the hidden layer as White, as Black sees the board */
} EvalState;

#endif
