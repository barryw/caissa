# Caissa, a chess engine in 6502 assembly for the Commodore 64.
#
#   make            the image, core/build/6502/core.bin, and its symbols, core.sym
#   make test       every test; without Colossus's files, a ChessCard ROM or Stockfish, those that play them are skipped
#   make clean      removes what the build made, by name: build/ and core/build/ also hold matches and data
#
# core/Makefile has the rest: what is needed, where the image goes (BASE, WORK, TT, ZP), the example hosts.
.PHONY: all test clean
all:
	@$(MAKE) --no-print-directory -C core core-image
test clean:
	@$(MAKE) --no-print-directory -C core $@
