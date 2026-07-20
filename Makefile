# Caïssa — single C engine (src/), front-ends (apps/), tests (test/).
#
#   make            -> build/cref            (host engine CLI: bestmove, selfplay)
#   make verify     -> perft vs python-chess + eval bit-exact vs texel_eval
#   make cref_mos   -> matched-config (__mos__) host oracle for 6502 fidelity
#   make c64        -> the playable C64 game (chess.prg) via tools/build_c64.sh
#   make nova       -> NovaChess low + extension-bank images via tools/build_nova.sh
#   make gate       -> tools/llvmmos_bench/speed_gate.sh (6502 fidelity + speed)
#   make clean      -> remove built binaries (NEVER rm -rf build/: it holds
#                      irreplaceable assets like build/colossus_extract)
#
# The 6502 / measurement tooling lives under tools/ (build scripts + sim + the
# Colossus harness); see README.md and docs/ARCHITECTURE.md.

CC      ?= cc
CFLAGS  ?= -O3 -Wall -Wno-unused-result
PYTHON  ?= python3

SRC     := src
BUILD   := build
# Search plugin: fullwidth (default) or selective (Colossus-style, stock C64). One TU
# is linked; both #include src/search_core.inc. `make SEARCH=selective ...`.
SEARCH  ?= fullwidth
# A selective build must define CREF_SEARCH_SELECTIVE for EVERY TU that links the
# search engine (search_core.inc) so the shared SearchConfig struct (src/search.h)
# is ABI-consistent across TUs. It comes from -D (not a #define inside one .c) for
# that reason. Full-width builds leave it undefined -> SearchConfig unchanged ->
# byte-identical reference preserved.
SELDEF  :=
ifeq ($(SEARCH),selective)
SELDEF  := -DCREF_SEARCH_SELECTIVE=1
endif
ENGINE  := $(SRC)/board.c $(SRC)/movegen.c $(SRC)/eval.c $(SRC)/search_$(SEARCH).c $(SRC)/egtb.c
HDRS    := $(wildcard $(SRC)/*.h $(SRC)/*.inc)
INC     := -I$(SRC)

.PHONY: all cli verify test cref_mos c64 nova gate clean

all: cli
cli: $(BUILD)/cref

$(BUILD)/cref: $(ENGINE) apps/cli/cref.c $(HDRS) | $(BUILD)
	$(CC) $(CFLAGS) $(SELDEF) $(INC) $(ENGINE) apps/cli/cref.c -o $@ -lm

# matched-config oracle (TT8 / MAX_PLY=7 / no history) for 6502 move-fidelity
cref_mos: $(BUILD)/cref_mos
$(BUILD)/cref_mos: $(ENGINE) apps/cli/cref.c $(HDRS) | $(BUILD)
	$(CC) -O3 -w -D__mos__ $(SELDEF) $(INC) $(ENGINE) apps/cli/cref.c -o $@ -lm

$(BUILD)/test_perft: $(SRC)/board.c $(SRC)/movegen.c $(SRC)/eval.c test/test_perft.c $(HDRS) | $(BUILD)
	$(CC) $(CFLAGS) $(INC) $(SRC)/board.c $(SRC)/movegen.c $(SRC)/eval.c test/test_perft.c -o $@
$(BUILD)/test_eval: $(SRC)/board.c $(SRC)/eval.c test/test_eval.c $(HDRS) | $(BUILD)
	$(CC) $(CFLAGS) $(INC) $(SRC)/board.c $(SRC)/eval.c test/test_eval.c -o $@
$(BUILD)/test_king_danger: $(SRC)/board.c $(SRC)/eval.c test/test_king_danger.c $(HDRS) | $(BUILD)
	$(CC) $(CFLAGS) $(INC) $(SRC)/board.c $(SRC)/eval.c test/test_king_danger.c -o $@
$(BUILD)/test_see: $(SRC)/board.c $(SRC)/movegen.c $(SRC)/eval.c test/test_see.c $(HDRS) | $(BUILD)
	$(CC) $(CFLAGS) $(INC) $(SRC)/board.c $(SRC)/movegen.c $(SRC)/eval.c test/test_see.c -o $@
$(BUILD)/test_gives_check: $(SRC)/board.c $(SRC)/movegen.c $(SRC)/eval.c test/test_gives_check.c $(HDRS) | $(BUILD)
	$(CC) $(CFLAGS) $(INC) $(SRC)/board.c $(SRC)/movegen.c $(SRC)/eval.c test/test_gives_check.c -o $@
$(BUILD)/test_search_limits: $(ENGINE) test/test_search_limits.c $(HDRS) | $(BUILD)
	$(CC) $(CFLAGS) $(SELDEF) $(INC) $(ENGINE) test/test_search_limits.c -o $@ -lm
$(BUILD)/test_search_safety: $(ENGINE) test/test_search_safety.c $(HDRS) | $(BUILD)
	$(CC) $(CFLAGS) $(SELDEF) $(INC) $(ENGINE) test/test_search_safety.c -o $@ -lm
$(BUILD)/test_search_safety_c64: $(SRC)/board.c $(SRC)/movegen.c $(SRC)/eval.c $(SRC)/search_selective.c $(SRC)/egtb.c test/test_search_safety.c $(HDRS) | $(BUILD)
	$(CC) $(CFLAGS) -DCREF_PROFILE_C64 -DCREF_SEARCH_SELECTIVE=1 $(INC) $(SRC)/board.c $(SRC)/movegen.c $(SRC)/eval.c $(SRC)/search_selective.c $(SRC)/egtb.c test/test_search_safety.c -o $@ -lm

$(BUILD)/test_nova_abi: $(SRC)/board.c $(SRC)/movegen.c $(SRC)/eval.c $(SRC)/search_fullwidth.c $(SRC)/egtb.c apps/nova/caissa_nova.c apps/nova/caissa_nova.h test/test_nova_abi.c $(HDRS) | $(BUILD)
	$(CC) $(CFLAGS) -DCREF_PROFILE_NOVA $(INC) -Iapps/nova $(SRC)/board.c $(SRC)/movegen.c $(SRC)/eval.c $(SRC)/search_fullwidth.c $(SRC)/egtb.c apps/nova/caissa_nova.c test/test_nova_abi.c -o $@ -lm
$(BUILD)/test_nova_search_floor: $(SRC)/board.c $(SRC)/movegen.c $(SRC)/eval.c $(SRC)/search_fullwidth.c $(SRC)/egtb.c test/test_nova_search_floor.c $(HDRS) | $(BUILD)
	$(CC) $(CFLAGS) -DCREF_PROFILE_NOVA $(INC) $(SRC)/board.c $(SRC)/movegen.c $(SRC)/eval.c $(SRC)/search_fullwidth.c $(SRC)/egtb.c test/test_nova_search_floor.c -o $@ -lm

# public engine<->UI API (src/caissa.c) + its test
$(BUILD)/test_api: $(ENGINE) $(SRC)/caissa.c test/test_api.c $(HDRS) | $(BUILD)
	$(CC) $(CFLAGS) $(SELDEF) $(INC) $(ENGINE) $(SRC)/caissa.c test/test_api.c -o $@ -lm

verify test: $(BUILD)/test_perft $(BUILD)/test_eval $(BUILD)/test_api $(BUILD)/test_king_danger $(BUILD)/test_see $(BUILD)/test_gives_check $(BUILD)/test_search_limits $(BUILD)/test_search_safety $(BUILD)/test_search_safety_c64 $(BUILD)/test_nova_abi $(BUILD)/test_nova_search_floor
	$(PYTHON) test/native_perft_check.py
	$(PYTHON) test/native_eval_check.py
	$(PYTHON) tools/generate_opening_book.py --check
	$(PYTHON) tools/generate_opening_book.py --max-ply 8 --output src/opening_book_nova.inc --check
	$(PYTHON) test/opening_book_check.py
	./$(BUILD)/test_api
	./$(BUILD)/test_king_danger
	./$(BUILD)/test_see
	./$(BUILD)/test_gives_check
	./$(BUILD)/test_search_limits
	./$(BUILD)/test_search_safety
	./$(BUILD)/test_search_safety_c64
	./$(BUILD)/test_nova_abi
	./$(BUILD)/test_nova_search_floor

c64:
	./tools/build_c64.sh

nova: $(BUILD)/CHESSENG.BIN $(BUILD)/CHESSRUL.BIN
$(BUILD)/CHESSENG.BIN: $(ENGINE) $(HDRS) apps/nova/caissa_nova.c apps/nova/caissa_nova.h apps/nova/nova_abi_6502.s apps/nova/nova_bank1_6502.s apps/nova/link.ld tools/build_nova.sh
	./tools/build_nova.sh $@ full
$(BUILD)/CHESSRUL.BIN: $(SRC)/board.c $(SRC)/movegen.c $(SRC)/eval.c $(HDRS) apps/nova/caissa_nova.c apps/nova/caissa_nova.h apps/nova/nova_abi_6502.s apps/nova/nova_bank1_6502.s apps/nova/link.ld tools/build_nova.sh
	./tools/build_nova.sh $@ rules

gate:
	bash tools/llvmmos_bench/speed_gate.sh

$(BUILD):
	mkdir -p $(BUILD)

clean:
	rm -f $(BUILD)/cref $(BUILD)/cref_mos $(BUILD)/test_eval $(BUILD)/test_perft \
		$(BUILD)/test_api $(BUILD)/test_king_danger $(BUILD)/test_see $(BUILD)/test_gives_check $(BUILD)/test_search_limits $(BUILD)/test_search_safety $(BUILD)/test_search_safety_c64 $(BUILD)/test_nova_abi $(BUILD)/test_nova_search_floor \
		$(BUILD)/CHESSENG.BIN $(BUILD)/CHESSENG.LOW $(BUILD)/CHESSENG.BANK $(BUILD)/CHESSENG.map \
		$(BUILD)/CHESSRUL.BIN $(BUILD)/CHESSRUL.LOW $(BUILD)/CHESSRUL.BANK $(BUILD)/CHESSRUL.map
