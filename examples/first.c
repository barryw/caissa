/* The first move of a game by the Caissa engine, for mos-c64-clang of the llvm-mos SDK. docs/GETTING-STARTED.md explains
 * it. The engine is the file CORE on the same disk. */
#include <cbm.h>
#include <stdio.h>

#include "caissa_core.h"

/* The engine calls hook with the number of an event in A. All but the tick, 0, may go to a function in C. */
void hook(void);
__asm__(
    "        .text\n"
    "hook:   tax\n"
    "        beq 1f\n"
    "        jmp heard\n"
    "1:      rts\n");                           /* A = 0: go on */

__attribute__((used)) void heard(uint8_t event)
{
    if (event == CAISSA_EVENT_INFO && CAISSA->depth_done >= 3) caissa_move_now();
}

int main(void)
{
    if (!caissa_is_loaded()) {
        cbm_k_setlfs(1, *(volatile uint8_t *)0xBA, 1);  /* the drive of this program; 1: to the address in the file */
        cbm_k_setnam("CORE");
        cbm_k_load(0, 0);
        if (!caissa_is_loaded()) return 1;
    }
    CAISSA->hook = hook;
    CAISSA->flags = CAISSA->depth = 0;
    CAISSA->nodes = CAISSA->jiffies = 0;
    caissa_new_game();
    if (caissa_go() != CAISSA_DONE) return 1;
    caissa_write_text();
    for (uint8_t i = 0; CAISSA->text[i]; i++) putchar(CAISSA->text[i]);
    putchar('\n');
    return 0;
}
