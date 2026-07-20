/* caissa_nova.h -- fixed-memory adapter used by the NovaChess assembly UI. */
#ifndef CAISSA_NOVA_H
#define CAISSA_NOVA_H

#include <stdint.h>

enum {
    NOVA_CAISSA_BOOT = 0,
    NOVA_CAISSA_INIT_PIECES,
    NOVA_CAISSA_GENERATE,
    NOVA_CAISSA_BESTMOVE,
    NOVA_CAISSA_MAKE,
    NOVA_CAISSA_BEGIN,
    NOVA_CAISSA_COMMIT,
    NOVA_CAISSA_UNDO,
    NOVA_CAISSA_ATTACKED,
    NOVA_CAISSA_IN_CHECK,
    NOVA_CAISSA_RECORD,
    NOVA_CAISSA_CLEAR_HISTORY,
    NOVA_CAISSA_REPETITION,
    NOVA_CAISSA_STATE,
    NOVA_CAISSA_TT_CLEAR
};

/* Legacy NovaChess globals. These names are converted to ENGINE_* constants from
 * the llvm-mos map, so the ca65 UI never depends on C struct layout. */
extern volatile uint8_t difficulty;
extern volatile uint16_t effort_seconds;
extern volatile uint16_t nova_search_elapsed_frames;
extern volatile uint8_t currentplayer;
extern volatile uint8_t Board88[128];
extern volatile uint8_t BestMoveFrom, BestMoveTo;
extern volatile uint8_t MoveCount, MoveListFrom[256], MoveListTo[256];

/* Low-stub/high-bank mailbox plus the allocator-managed XRAM TT location. */
extern volatile uint8_t nova_command, nova_result;
extern volatile uint8_t nova_move_from, nova_move_to;
extern volatile uint8_t nova_tt_base[3], nova_tt_ready;

void nova_caissa_boot(void);
void nova_caissa_dispatch(void);

/* Low-RAM assembly entry used once by NovaChess after boot. */
void nova_chess_reserve_tt(void);
void nova_chess_load_bank(void);

#endif
