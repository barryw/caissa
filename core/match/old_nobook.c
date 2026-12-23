/* The old engine's CLI with its opening book off: match openings start both
 * sides thinking (Colossus's book is off too). */
#define main cref_main
#include "../../apps/cli/cref.c"
#undef main

int main(int argc, char **argv) {
    search_set_book_enabled(0);
    return cref_main(argc, argv);
}
