/* Places the 6502 core and checks the limits of its memory. BASE, WORK, TT, TT_KB, ZP, BOOK,
 * ROMS and CLASSIC come from the command line. A region counts with its whole limit, so that a build
 * that fits today still fits when later code fills it. */

CODE_LIMIT = 14336;
EVAL_LIMIT = 8192;
GAME_LIMIT = 2048;
BOOK_LIMIT = 2048;
WORK_LIMIT = 4096;
IMAGE_END = BASE + CODE_LIMIT + EVAL_LIMIT + GAME_LIMIT + (BOOK ? BOOK_LIMIT : 0);

ENTRY(image_start)

SECTIONS
{
    . = BASE;
    image_start = .;
    .text : { *(.text.front) *attack.o(.text) *(.text.gap) *moves.o(.text) *(.text.still) *(.text) *fen.o(.host) *(.text.book) }
    text_end = .;
    /* The tables, which begin pages, take the last ones, and the rest of the host calls what they
     * leave there. So the room that is left is in one piece, before them. */
    .tables BASE + CODE_LIMIT - 0x600 : { tables_start = .; *(SORT_BY_ALIGNMENT(.rodata) SORT_BY_ALIGNMENT(.rodata.*)) *(.host) }
    code_end = .;
    .eval BASE + CODE_LIMIT : { *(.eval) *(.eval.code) }
    eval_end = .;
    /* What a user interface plugs into. It is behind all that plays, which so lies where it did without it. Filled up,
     * so that the length in the header, by which the placers go, is that of the room to grow, too.
     * The last three bytes are the version, for the header has no room for it. */
    .game BASE + CODE_LIMIT + EVAL_LIMIT : { *(.game) game_end = .; . += MAX(BASE + CODE_LIMIT + EVAL_LIMIT + GAME_LIMIT - 3, .) - .; *(.version) }
    .book BASE + CODE_LIMIT + EVAL_LIMIT + GAME_LIMIT : { *(.book) }
    load_end = .;
    /DISCARD/ : { *(.comment) }
}

ASSERT(BASE % 256 == 0 && WORK % 256 == 0 && TT % 256 == 0, "BASE, WORK and TT must begin a page")
ASSERT(TT_KB == 0 || TT_KB == 2 || TT_KB == 4 || TT_KB == 12, "TT_KB must be 0, 2, 4 or 12")
ASSERT(TT_KB != 12 || (TT == 0xC000 && ROMS == 0 && CLASSIC == 1), "a table of 12 KB needs TT=0xC000, ROMS=0 and EVAL=classic")
/* It goes on under the I/O to $DFFF, and then from $F000 to the end of the memory: src/table.s switches both out. */
TT_END = TT + (TT_KB == 12 ? 0x4000 : TT_KB * 1024);
ASSERT(BOOK == 0 || BOOK == 1, "BOOK must be 0 or 1")
ASSERT(text_end <= tables_start && code_end - BASE <= CODE_LIMIT, "code and fixed tables exceed 14336 bytes")
ASSERT(eval_end - (BASE + CODE_LIMIT) <= EVAL_LIMIT, "evaluation data exceeds 8192 bytes")
ASSERT(game_end - (BASE + CODE_LIMIT + EVAL_LIMIT) <= GAME_LIMIT - 3, "the interface for a game exceeds 2045 bytes")
ASSERT(BOOK == 0 || SIZEOF(.book) <= BOOK_LIMIT, "the book exceeds 2048 bytes")

/* The BASIC ROM, then the I/O and the KERNAL ROM. With ROMS=0 the host has them switched out while a call runs, but
 * the I/O stays closed, and the page of the vectors. tools/place.s and place.py have the rules of ROMS=0. */
RAM_END = ROMS ? 0xA000 : 0xD000;
HIGH_START = ROMS ? 0xC000 : 0xE000;
HIGH_END = ROMS ? 0xD000 : 0xFF00;
ASSERT(ROMS == 0 || ROMS == 1, "ROMS must be 0 or 1")
ASSERT(BASE + CODE_LIMIT <= RAM_END || (BASE >= HIGH_START && BASE + CODE_LIMIT <= HIGH_END),
       "code touches $A000-$BFFF or $D000-$FFFF; with ROMS=0, $D000-$DFFF or $FF00-$FFFF")
ASSERT(BASE + CODE_LIMIT + EVAL_LIMIT + GAME_LIMIT <= RAM_END,
       "evaluation data or game.s touches $A000-$BFFF or $D000-$FFFF; with ROMS=0, $D000-$DFFF or $FF00-$FFFF")
ASSERT(BOOK == 0 || BASE + CODE_LIMIT + EVAL_LIMIT + GAME_LIMIT + BOOK_LIMIT <= RAM_END,
       "book touches $A000-$BFFF or $D000-$FFFF; with ROMS=0, $D000-$DFFF or $FF00-$FFFF")
ASSERT(WORK + WORK_LIMIT <= RAM_END || (WORK >= HIGH_START && WORK + WORK_LIMIT <= HIGH_END),
       "working memory touches $A000-$BFFF or $D000-$FFFF; with ROMS=0, $D000-$DFFF or $FF00-$FFFF")
ASSERT(TT_KB == 0 || TT_KB == 12 || TT_END <= RAM_END || (TT >= HIGH_START && TT_END <= HIGH_END),
       "transposition table touches $A000-$BFFF or $D000-$FFFF; with ROMS=0, $D000-$DFFF or $FF00-$FFFF")

/* The zero page and the stack; and nothing twice. */
ASSERT(BASE >= 0x200, "the image touches the zero page or the stack")
ASSERT(WORK >= 0x200, "working memory touches the zero page or the stack")
ASSERT(TT_KB == 0 || TT >= 0x200, "transposition table touches the zero page or the stack")
ASSERT(WORK + WORK_LIMIT <= BASE || WORK >= IMAGE_END, "working memory and the image overlap")
ASSERT(TT_KB == 0 || TT_END <= BASE || TT >= IMAGE_END,
       "transposition table and the image overlap")
ASSERT(TT_KB == 0 || TT_END <= WORK || TT >= WORK + WORK_LIMIT,
       "transposition table and working memory overlap")

ASSERT(header_end == BASE + 0x80, "the header is not at BASE")
ASSERT(attack_scan == BASE + 0x100, "more than a page before attack.s, which begins one")
ASSERT(tick / 256 == only_tick / 256 && tick / 256 == ahead / 256, "hook_in takes tick, only_tick and ahead to be in one page")

/* A taken branch to another page costs a cycle, and the hottest code has none. */
ASSERT(move_legal / 256 == legality_end / 256, "move_legal crosses a page: slower, move it")
ASSERT(in_check_after / 256 == check_end / 256, "in_check_after crosses a page: slower, move it")
ASSERT(piece_w / 256 == (loop_end_w - 1) / 256, "gen_captures crosses a page: slower, move it")
ASSERT(piece_b / 256 == (loop_end_b - 1) / 256, "gen_captures crosses a page: slower, move it")
ASSERT(quiet_from / 256 == quiet_end / 256, "find_best_quiet crosses a page: slower, move it")

/* The first and the last that stage_jump branches to. */
ASSERT(stage_from - stage_make_quiets <= 128 && stage_quiets - stage_from <= 127,
       "a stage of next is too far from stage_jump")

/* What position.s and the evaluation take for granted. */
ASSERT(position_end == update_quiet, "quiet_finish must run on into update_quiet")
ASSERT(MAKE_VECTORS % 256 == 0, "make finds no vectors")
