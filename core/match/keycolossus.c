/* fastcolossus with the C64's keyboard matrix. While Colossus thinks on our time it uses the
 * KERNAL's key buffer ($C6) as scratch and looks at the keyboard itself, $DC01, so a move poked
 * into the buffer never arrives. One more command to those of fastcolossus's server:
 *   X [column row]...   hold exactly these keys, none to let go of all     -> OK
 * ../../tools/fastcolossus/fastcolossus.c is used as it is. Without a key held it runs the same.
 */
#include "cpu6502.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t matrix_step(cpu6502_t *c);
static char *serve_keys(char *line, int size, FILE *f);
#define cpu6502_step matrix_step
#define fgets serve_keys
#include "../../tools/fastcolossus/fastcolossus.c"
#undef cpu6502_step
#undef fgets

static uint8_t held[8];     /* for each column (bit of $DC00) the rows (bits of $DC01) */

static uint8_t matrix_read(cpu6502_t *c, uint16_t a) {
    uint8_t v = c64_read(c, a);
    if (a == 0xDC01 && (loram(c) || hiram(c)) && charen(c))
        for (int i = 0; i < 8; i++)
            if (!(((c64_t *)c->hook_ctx)->io[0xC00] >> i & 1)) v &= (uint8_t)~held[i];
    return v;
}

static uint8_t matrix_step(cpu6502_t *c) {
    c->read_hook = matrix_read;
    return cpu6502_step(c);
}

static char *serve_keys(char *line, int size, FILE *f) {
    while (fgets(line, size, f)) {
        if (line[0] != 'X') return line;
        memset(held, 0, sizeof held);
        strtok(line, " \t\r\n");
        for (char *a, *b; (a = strtok(NULL, " \t\r\n")) && (b = strtok(NULL, " \t\r\n"));)
            held[atoi(a) & 7] |= (uint8_t)(1 << (atoi(b) & 7));
        puts("OK");
    }
    return NULL;
}
