#include <stdio.h>
#include "caissa_nova.h"

static int fails;

static void ok(int cond, const char *name) {
    printf("  [%s] %s\n", cond ? "ok " : "FAIL", name);
    if (!cond) fails++;
}

static int has_move(unsigned from, unsigned to) {
    unsigned i;
    for (i = 0; i < MoveCount; i++)
        if (MoveListFrom[i] == from && (MoveListTo[i] & 0x7F) == to) return 1;
    return 0;
}

int main(void) {
    nova_caissa_boot();
    ok(effort_seconds == 5 && nova_search_elapsed_frames == 0,
       "Nova ABI defaults to the five-second easy effort");
    ok(currentplayer == 1, "Nova ABI starts with white to move");
    ok(Board88[0] == 0x34 && Board88[112] == 0xB4,
       "Nova ABI preserves legacy black/white Board88 encoding");

    nova_command = NOVA_CAISSA_GENERATE;
    nova_caissa_dispatch();
    ok(MoveCount == 20, "Nova ABI exposes 20 legal start moves");
    ok(has_move(0x64, 0x44), "Nova ABI exposes e2-e4");

    nova_move_from = 0x64;
    nova_move_to = 0x44;
    nova_command = NOVA_CAISSA_COMMIT;
    nova_caissa_dispatch();
    ok(nova_result <= 1 && currentplayer == 0, "Nova ABI commits e2-e4");
    ok(Board88[0x64] == 0x30 && Board88[0x44] == 0xB1,
       "Nova ABI synchronizes the public board after commit");

    difficulty = 3;
    nova_command = NOVA_CAISSA_BESTMOVE;
    nova_caissa_dispatch();
    ok(BestMoveFrom != 0xFF && BestMoveTo != 0xFF,
       "Nova ABI returns an engine reply");
    ok(effort_seconds == 120, "Nova ABI maps expert to 120 seconds");

    printf("Nova ABI: %s\n", fails ? "FAIL" : "PASS");
    return fails ? 1 : 0;
}
