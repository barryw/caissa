/* Places the 6502 core and checks the limits of its memory. BASE, WORK, TT, TT_KB, ZP and
 * BOOK come from the command line. A region counts with its whole limit, so that a build
 * that fits today still fits when later code fills it. */

CODE_LIMIT = 14336;
EVAL_LIMIT = 8192;
BOOK_LIMIT = 2048;
WORK_LIMIT = 4096;
IMAGE_END = BASE + CODE_LIMIT + EVAL_LIMIT + (BOOK ? BOOK_LIMIT : 0);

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
    .eval BASE + CODE_LIMIT : { *(.eval) }
    eval_end = .;
    .book BASE + CODE_LIMIT + EVAL_LIMIT : { *(.book) }
    load_end = BOOK ? . : eval_end;
    /DISCARD/ : { *(.comment) }
}

ASSERT(BASE % 256 == 0 && WORK % 256 == 0 && TT % 256 == 0, "BASE, WORK and TT must begin a page")
ASSERT(TT_KB == 0 || TT_KB == 2 || TT_KB == 4, "TT_KB must be 0, 2 or 4")
ASSERT(BOOK == 0 || BOOK == 1, "BOOK must be 0 or 1")
ASSERT(text_end <= tables_start && code_end - BASE <= CODE_LIMIT, "code and fixed tables exceed 14336 bytes")
ASSERT(eval_end - (BASE + CODE_LIMIT) <= EVAL_LIMIT, "evaluation data exceeds 8192 bytes")
ASSERT(BOOK == 0 || SIZEOF(.book) <= BOOK_LIMIT, "the book exceeds 2048 bytes")

/* The BASIC ROM, then the I/O and the KERNAL ROM. */
ASSERT(BASE + CODE_LIMIT <= 0xA000 || (BASE >= 0xC000 && BASE + CODE_LIMIT <= 0xD000),
       "code touches $A000-$BFFF or $D000-$FFFF")
ASSERT(BASE + CODE_LIMIT + EVAL_LIMIT <= 0xA000,
       "evaluation data touches $A000-$BFFF or $D000-$FFFF")
ASSERT(BOOK == 0 || BASE + CODE_LIMIT + EVAL_LIMIT + BOOK_LIMIT <= 0xA000,
       "book touches $A000-$BFFF or $D000-$FFFF")
ASSERT(WORK + WORK_LIMIT <= 0xA000 || (WORK >= 0xC000 && WORK + WORK_LIMIT <= 0xD000),
       "working memory touches $A000-$BFFF or $D000-$FFFF")
ASSERT(TT_KB == 0 || TT + TT_KB * 1024 <= 0xA000 || (TT >= 0xC000 && TT + TT_KB * 1024 <= 0xD000),
       "transposition table touches $A000-$BFFF or $D000-$FFFF")

/* The zero page and the stack; and nothing twice. */
ASSERT(BASE >= 0x200, "the image touches the zero page or the stack")
ASSERT(WORK >= 0x200, "working memory touches the zero page or the stack")
ASSERT(TT_KB == 0 || TT >= 0x200, "transposition table touches the zero page or the stack")
ASSERT(WORK + WORK_LIMIT <= BASE || WORK >= IMAGE_END, "working memory and the image overlap")
ASSERT(TT_KB == 0 || TT + TT_KB * 1024 <= BASE || TT >= IMAGE_END,
       "transposition table and the image overlap")
ASSERT(TT_KB == 0 || TT + TT_KB * 1024 <= WORK || TT >= WORK + WORK_LIMIT,
       "transposition table and working memory overlap")

ASSERT(header_end == BASE + 0x80, "the header is not at BASE")
ASSERT(attack_scan == BASE + 0x100, "more than a page before attack.s, which begins one")

/* A taken branch to another page costs a cycle, and the hottest code has none. */
ASSERT(move_legal / 256 == legality_end / 256, "move_legal crosses a page: slower, move it")
ASSERT(in_check_after / 256 == check_end / 256, "in_check_after crosses a page: slower, move it")
ASSERT(piece_w / 256 == (loop_end_w - 1) / 256, "gen_captures crosses a page: slower, move it")
ASSERT(piece_b / 256 == (loop_end_b - 1) / 256, "gen_captures crosses a page: slower, move it")
ASSERT(quiet_from / 256 == quiet_end / 256, "find_best_quiet crosses a page: slower, move it")

/* The first and the last that stage_jump branches to. */
ASSERT(stage_from - stage_make_quiets <= 128 && stage_quiets - stage_from <= 127,
       "a stage of next is too far from stage_jump")

/* What position.s and eval.s take for granted. */
ASSERT(position_end == update_quiet, "quiet_finish must run on into update_quiet")
ASSERT(MAKE_VECTORS % 256 == 0, "make finds no vectors")
ASSERT(white_end - evaluate_white == black_end - evaluate_black && white_end - evaluate_white < 256,
       "an event patches both copies of the evaluation at the same offset")
