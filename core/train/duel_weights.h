/* Weights that duel.c fills in, by the names of the generated headers. */
static int8_t WEIGHT[768][8];
static int16_t BIAS[8];
static int16_t OUTPUT_BIAS;
#ifdef CURVE
static int8_t SIGN[8];
static uint8_t WHOLE[4][256], HALF[4][128];
#else
#define NET_SHIFT 6
static int8_t OUTPUT[2][8];
static uint8_t PRODUCT[382];
#endif
