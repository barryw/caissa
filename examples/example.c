/* An example host of the Caissa core in C, for the C64: make hosts builds it and a disk with it.
 *
 * It loads the core, plays both sides of a game, thinks for five seconds while an interrupt of its own counts the
 * frames of the screen, ends a search when a key is pressed, takes moves back, and leaves the screen as it was.
 *
 * Memory: this program from $0801 to $1FFF, the core with its working memory and table from $2000 to $9FFF, the
 * stack of the compiler from $CFFF down. The linker stops if the program gets too long.
 *
 * It has to be built with -mlto-zp=0. Without that llvm-mos may put any variable into the zero page, where the core
 * works too, and neither the log nor what an interrupt uses may be there during a call. */
#include <cbm.h>
#include <c64.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "caissa_core.h"

#define HALF_MOVES 10
#define TAKEN_BACK 3
#define NODES 100
#define TIME 300                    /* jiffies, 60 a second for PAL and NTSC */

#define SCREEN   ((uint8_t *)0x0400)
#define COLOURS  ((uint8_t *)0xD800)
#define KEYS     (*(volatile uint8_t *)0xC6)        /* how many keys wait to be read */
#define JIFFY    (*(volatile uint8_t *)0xA2)        /* the low byte of the KERNAL's clock */
#define DEVICE   (*(volatile uint8_t *)0xBA)        /* the drive that this program came from */
#define CURSOR_ROW    (*(volatile uint8_t *)0xD6)
#define CURSOR_COLUMN (*(volatile uint8_t *)0xD3)
#define IRQ      (*(volatile uint16_t *)0x0314)
/* The low byte of the vector at $0318, by which RESTORE goes. The KERNAL (901227-03) has it at $FE47, and at $FEC1 an RTI.
 * Only this byte is written: between two writes RESTORE would jump to a mixed address. That is right only while the vector
 * holds the KERNAL's own address: if a cartridge, fastloader or monitor has moved it, set both bytes, best while nothing
 * can cause an NMI. */
#define NMI_LOW  (*(volatile uint8_t *)0x0318)
#define RTI_LOW  0xC1

/* What runs while the core does: in assembly, and without the zero page that the core uses. Its variables are here,
 * so that the compiler does not place them. The clock of the KERNAL, $A0 to $A2, is not the core's. */
extern volatile uint16_t frames, calls, old_irq;
extern volatile uint8_t stop_on_key, stopped_at;
void frame(void);
void tell_time(void);

#define TEXT_OF(x) #x
#define TEXT(x) TEXT_OF(x)
__asm__(
    "        .section .bss.interrupt,\"aw\",@nobits\n"
    "        .globl frames, calls, old_irq, stop_on_key, stopped_at\n"
    "frames:      .zero 2\n"
    "calls:       .zero 2\n"
    "old_irq:     .zero 2\n"
    "stop_on_key: .zero 1\n"
    "stopped_at:  .zero 1\n"

    /* The interrupt, by way of $0314: the KERNAL has saved A, X and Y. */
    "        .section .text.interrupt,\"ax\"\n"
    "        .globl frame, tell_time\n"
    "frame:  lda 0xD019\n"
    "        and #1\n"
    "        beq 2f\n"                          /* not the screen's */
    "        sta 0xD019\n"
    "        inc frames\n"
    "        bne 1f\n"
    "        inc frames+1\n"
    "1:      lda stop_on_key\n"
    "        beq 3f\n"
    "        lda 0xC6\n"
    "        beq 3f\n"
    "        lda 0xA2\n"
    "        sta stopped_at\n"
    "        lda #0\n"                          /* once is enough */
    "        sta stop_on_key\n"
    "        jsr " TEXT(CAISSA_BASE) "+" TEXT(CAISSA_STOP) "\n"
    "3:      jmp 0xEA81\n"                      /* registers back, and RTI */
    "2:      jmp (old_irq)\n"

    /* The callback: the time in X and Y, and A = 0, go on. The clock may go on between two reads. */
    "tell_time:\n"
    "        inc calls\n"
    "        bne 1f\n"
    "        inc calls+1\n"
    "1:      ldy 0xA1\n"
    "        ldx 0xA2\n"
    "        cpy 0xA1\n"
    "        bne 1b\n"
    "        lda #0\n"
    "        rts\n"
    "        .text\n");

/* What was found, for tests/vice_check.py, which reads it from memory. */
struct result { uint16_t move; int16_t score; uint32_t nodes; uint8_t depth; };
__attribute__((used)) volatile struct {
    struct result searches[HALF_MOVES + 3];
    uint8_t count;
    uint16_t jiffies, frames, calls, late;      /* late: jiffies from the key to the end of the search */
} report;

static uint16_t game[HALF_MOVES];               /* the log */
static uint8_t old_screen[1000], old_colours[1000];
static uint8_t old_nmi;

static void take_interrupts(void)
{
    /* The KERNAL would go to BASIC if RUN/STOP is held with RESTORE, in the middle of a call, with the core's bytes in
     * the zero page. */
    old_nmi = NMI_LOW;
    NMI_LOW = RTI_LOW;
    old_irq = IRQ;
    __asm__ volatile("sei");
    IRQ = (uint16_t)frame;
    VIC.ctrl1 &= 0x7F;
    VIC.rasterline = 250;                       /* below the text */
    VIC.irr = 1;
    VIC.imr = 1;
    __asm__ volatile("cli");
}

static void give_interrupts_back(void)
{
    __asm__ volatile("sei");
    VIC.imr = 0;
    VIC.irr = 1;
    IRQ = old_irq;
    __asm__ volatile("cli");
    NMI_LOW = old_nmi;
}

/* Neither the interrupt nor the clock may change it half-way. */
static uint16_t read_word(const volatile uint16_t *word)
{
    uint16_t value;

    do value = *word; while (value != *word);
    return value;
}

static uint16_t jiffies(void)
{
    uint8_t high, low;

    do {
        high = *(volatile uint8_t *)0xA1;
        low = JIFFY;
    } while (high != *(volatile uint8_t *)0xA1);
    return high << 8 | low;
}

static void wait_for_key(void)
{
    while (!KEYS) ;
    KEYS = 0;
}

/* Small letters here are the capitals that a C64 begins with.
 * printf takes 3 KB more, and then program and variables reach the core. */
static void print(const char *text)
{
    while (*text) putchar(*text++);
}

static void print_number(int32_t number)
{
    char digits[11];
    uint8_t n = 0;

    if (number < 0) {
        putchar('-');
        number = -number;
    }
    do digits[n++] = '0' + (uint8_t)(number % 10); while (number /= 10);
    while (n) putchar(digits[--n]);
}

static void print_square(uint8_t square)
{
    putchar('a' + (square & 7));
    putchar('1' + (square >> 4));
}

/* Writes down and prints what the search has found. */
static uint16_t show(void)
{
    volatile struct result *r = &report.searches[report.count++];
    uint8_t piece = CAISSA_PROMOTION(CAISSA->best);

    r->move = CAISSA->best;
    r->score = CAISSA->score;
    r->nodes = CAISSA->nodes_done;
    r->depth = CAISSA->depth_done;
    print_square(CAISSA_FROM(r->move));
    print_square(CAISSA_TO(r->move));
    if (piece) putchar(piece == CAISSA_ROOK ? 'r' : piece == CAISSA_BISHOP ? 'b' : 'n');
    putchar(' ');
    print_number(r->score);
    putchar(' ');
    print_number(r->nodes);
    putchar(' ');
    print_number(r->depth);
    putchar('\n');
    return r->move;
}

/* Every call may refuse. Then nothing after it makes sense: run ends, and main leaves as always. */
static uint8_t refused(uint8_t status)
{
    if (status == CAISSA_DONE) return 0;
    print("the core refuses: status ");
    print_number(status);
    putchar('\n');
    return 1;
}

static void set_limits(uint16_t time, uint32_t nodes, uint8_t depth)
{
    CAISSA->jiffies = time;
    CAISSA->nodes = nodes;
    CAISSA->depth = depth;
    CAISSA->callback = time ? tell_time : 0;    /* only a time limit needs it */
}

static void run(void)
{
    uint16_t began, first;
    uint8_t status;

    CAISSA->flags = 0;
    CAISSA->log = game;
    CAISSA->log_max = HALF_MOVES;
    if (refused(caissa_init())) return;

    puts("move, score, nodes, depth");
    set_limits(0, NODES, 0);
    for (uint8_t i = 0; i < HALF_MOVES; i++) {
        if (refused(caissa_search())) return;
        print_number(i + 1);
        print(". ");
        if (refused(caissa_make(show()))) return;
    }

    set_limits(TIME, 0, 0);
    began = jiffies();
    first = read_word(&frames);
    if (refused(caissa_search())) return;
    report.jiffies = jiffies() - began;
    report.frames = read_word(&frames) - first;
    report.calls = read_word(&calls);
    print_number(report.jiffies);
    print(" jiffies, ");
    print_number(report.frames);
    print(" frames: ");
    show();

    puts("press a key to end the search");
    set_limits(0, 0, 32);                       /* the deepest there is: it takes for ever */
    CAISSA->depth_done = 0;                     /* so that who looks at it never sees that of the search before */
    KEYS = 0;
    stop_on_key = 1;
    status = caissa_search();
    report.late = (uint8_t)(JIFFY - stopped_at);
    /* A key that comes now must not end the next search. */
    stop_on_key = 0;
    CAISSA->stopped = 0;
    KEYS = 0;
    if (refused(status)) return;
    show();

    for (uint8_t i = 0; i < TAKEN_BACK; i++)
        if (refused(caissa_take_back())) return;
    print_number(TAKEN_BACK);
    print(" taken back: ");
    set_limits(0, NODES, 0);
    if (refused(caissa_search())) return;
    show();
}

int main(void)
{
    uint8_t row, column;

    if (!caissa_is_loaded()) {
        puts("loading the core");
        cbm_k_setlfs(1, DEVICE, 1);             /* 1: to the address in the file */
        cbm_k_setnam("CORE");
        cbm_k_load(0, 0);
        if (!caissa_is_loaded()) {
            puts("there is no core on this disk");
            return 1;
        }
    }
    memcpy(old_screen, SCREEN, sizeof old_screen);
    memcpy(old_colours, COLOURS, sizeof old_colours);
    row = CURSOR_ROW;
    column = CURSOR_COLUMN;
    putchar(147);                               /* clears the screen */
    take_interrupts();
    run();
    give_interrupts_back();
    puts("press a key to leave");
    wait_for_key();
    memcpy(SCREEN, old_screen, sizeof old_screen);
    memcpy(COLOURS, old_colours, sizeof old_colours);
    /* PLOT of the KERNAL puts the cursor back. */
    __asm__ volatile("clc\njsr 0xFFF0" : "+x"(row), "+y"(column) : : "a", "c", "v");
    return 0;
}
