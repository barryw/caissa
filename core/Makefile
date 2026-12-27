# Lean C64 core.
#
# Needed from outside the repository:
# - Python 3 with python-chess, numpy and pytest (PY=).
# - llvm-mos, for the 6502 core, the timing kernels and their tests (MOS= is its bin
#   directory).
# - To run Colossus, in matches and in the tests that play it:
#   - build/colossus_extract/runtime/ready.ram.bin and ready_cpu.ram.bin in the
#     repository root, git-ignored memory snapshots of Colossus waiting for input. They
#     are made with VICE and the Colossus disk image, from the repository root:
#         python3 tools/dump_colossus_runtime.py
#         python3 tools/dump_colossus_runtime.py --bank cpu --tag ready_cpu --no-boot
#     See docs/colossus.md.
#   - optional: the C64 character ROM, chargen-901225-01.bin of VICE, looked for in
#     ~/Git/vice-macos/vice/data/C64/ or at FC_CHARGEN=/path/to/file. It only draws the
#     pieces: moves and cycle counts were the same without it.
# - To run The Final ChessCard: CHESSCARD_ROMS=/path/to/directory with its program ROMs (32 KB files, known by
#   their SHA-1, see match/chesscard.py). Without it the tests that play it are skipped.
# - Stockfish, to make openings (match/make_openings.py) and for matches against `stockfish:ELO`;
#   without it one test is skipped.
PY ?= python3
FC := ../tools/fastcolossus/fastcolossus
CFLAGS ?= -O2
# The evaluation of the 6502 core: see RESULTS.md.
DEFAULT := curve
EVAL ?= $(DEFAULT)
CFLAGS += -std=c99 -Wall -Wextra
SANITIZE := -fsanitize=address,undefined -fno-sanitize-recover=all

# Every evaluation builds into build/EVAL/, the default too, so a binary made with
# one evaluation is never taken for another.
B := build/$(EVAL)
# net8 and net16 are one source with their own number of hidden units and weights.
HIDDEN := $(patsubst net%,%,$(filter net%,$(EVAL)))
SOURCE := model/eval_$(if $(HIDDEN),net,$(EVAL))
INCLUDES := -Imodel -Ibuild -DEVAL_HEADER='"$(notdir $(SOURCE)).h"' \
            $(if $(HIDDEN),-DNET_HIDDEN=$(HIDDEN) -DNET_WEIGHTS='"$(EVAL)_weights.h"')
MODEL := model/position.c model/moves.c model/search.c $(SOURCE).c
DATA := $(if $(filter-out seed,$(EVAL)),model/$(EVAL)_weights.h)
MODEL_DEPS := $(MODEL) $(DATA) model/position.h model/moves.h model/search.h model/eval.h $(SOURCE).h \
              build/hash_keys.h
# test_search is also built with other table and move storage sizes.
SIZES := tt0 tt256 s330
SIZE_tt0 := -DTT_ENTRIES=0
SIZE_tt256 := -DTT_ENTRIES=256
SIZE_s330 := -DSTORAGE_MOVES=330
C_TESTS := $(B)/test_position $(B)/test_moves $(B)/test_eval \
           $(B)/test_search $(SIZES:%=$(B)/test_search-%)

# Timing kernels of hand, net8 and net16, and what their updates and evaluations cost:
#   make EVAL=hand build/hand/kernel.bin
#   build/hand/run_timing build/hand/kernel 6502/timing/positions.txt 1750
# Code longer than its 2 KB runs into the tables, which is an error.
MOS ?= $(HOME)/Git/llvm-mos/build/bin
TIMING := 6502/timing
LAYOUT := --image-base=0 -e 0 --section-start=.text=0x0800 --section-start=.rodata=0x1000 \
          --section-start=.work=0x6000 --section-start=.shared=0x7000 --section-start=.position=0x8000

$(B)/run_timing: $(TIMING)/run_timing.c model/main.c ../tools/fast6502_bridge/cpu6502.c \
                 ../tools/fast6502_bridge/cpu6502.h $(MODEL_DEPS)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(INCLUDES) -I../tools/fast6502_bridge -DEVAL_SOURCE='"$(notdir $(SOURCE)).c"' \
	    $< ../tools/fast6502_bridge/cpu6502.c $(filter-out $(SOURCE).c,$(MODEL)) -o $@

$(B)/tables.inc: $(B)/run_timing
	$< tables > $@.tmp && mv $@.tmp $@

$(B)/kernel.elf: $(TIMING)/$(EVAL).s $(B)/tables.inc
	@test -x $(MOS)/llvm-mc && test -x $(MOS)/ld.lld || \
	    { echo "the timing tests need the llvm-mos toolchain, not found in $(MOS)" >&2; exit 1; }
	$(MOS)/llvm-mc -triple=mos -mcpu=mos6502 -filetype=obj -I$(B) $< -o $(B)/kernel.o
	$(MOS)/ld.lld $(LAYOUT) $(B)/kernel.o -o $@

$(B)/kernel.bin: $(B)/kernel.elf
	$(MOS)/llvm-nm -g $< > $(B)/kernel.sym
	$(MOS)/llvm-objcopy -O binary $< $@

$(B)/kernel.size: $(B)/kernel.elf
	$(MOS)/llvm-size -A $< > $@.tmp && mv $@.tmp $@

# The 6502 core: core.bin and core.sym in IMAGE, build/6502. BASE, WORK, TT and ZP place it (numbers as
# 0x2000; the first three begin a page), TT_KB is 0, 2 or 4, and BOOK=1 adds the opening book, 6502/book.bin,
# which train/make_book.py makes. Left out, WORK is the first page after the image, with room for the
# book whether it is there or not, and TT the first after WORK. 6502/link.ld checks that all of it lies
# in RAM that is free, and nothing twice.
#   make core-image build/6502/shadow
#   build/6502/shadow build/6502/core 6502/timing/positions.txt 1750
BASE := 0x2000
WORK := $(shell printf '0x%04X' $$(($(BASE) + 0x6000)))
TT := $(shell printf '0x%04X' $$(($(WORK) + 0x1000)))
TT_KB := 4
ZP := 0x02
BOOK := 0
STORAGE_MOVES := 448
ASM := 6502
IMAGE := build/6502
CORE_VARIABLES := $(foreach v,BASE WORK TT TT_KB ZP BOOK STORAGE_MOVES,--defsym=$(v)=$($(v)))
CORE_OBJECTS := $(patsubst %,$(IMAGE)/%.o,attack moves position eval exchange table bareking search api fen book tables)

.PHONY: core-image FORCE
core-image: $(IMAGE)/core.bin

# Changes when a variable does, so that the image is built again. A second later, for make 3.81 of macOS compares
# whole seconds: what was built in this one would pass for newer.
$(IMAGE)/variables: FORCE
	@mkdir -p $(@D)
	@echo '$(CORE_VARIABLES)' | cmp -s - $@ || { test ! -e $@ || sleep 1; echo '$(CORE_VARIABLES)' > $@; }

$(IMAGE)/gen_tables: $(ASM)/gen_tables.c model/curve_weights.h build/hash_keys.h
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -Imodel -Ibuild $< -o $@

$(IMAGE)/tables.s: $(IMAGE)/gen_tables
	$< tables > $@.tmp && mv $@.tmp $@
$(IMAGE)/constants.inc: $(IMAGE)/gen_tables
	$< constants > $@.tmp && mv $@.tmp $@

$(IMAGE)/%.o: $(ASM)/%.s $(ASM)/layout.inc $(IMAGE)/constants.inc $(IMAGE)/variables
	$(ASSEMBLE)
$(IMAGE)/book.o: $(ASM)/book.bin
$(IMAGE)/tables.o: $(IMAGE)/tables.s $(IMAGE)/variables
	$(ASSEMBLE)

# Without --mos-force-pcrel-reloc, llvm-mc cuts the distance of a branch that is too long and
# says nothing; with it the linker refuses.
define ASSEMBLE
@test -x $(MOS)/llvm-mc && test -x $(MOS)/ld.lld || \
    { echo "the 6502 core needs the llvm-mos toolchain, not found in $(MOS)" >&2; exit 1; }
$(MOS)/llvm-mc -triple=mos -mcpu=mos6502x --mos-force-pcrel-reloc -filetype=obj \
    -I$(ASM) -I$(IMAGE) $(CORE_VARIABLES) $< -o $@
endef

$(IMAGE)/core.elf: $(CORE_OBJECTS) $(ASM)/link.ld
	$(MOS)/ld.lld $(CORE_VARIABLES) -T $(ASM)/link.ld $(CORE_OBJECTS) -o $@

# The symbols without -g: layout.inc defines its names in every object.
$(IMAGE)/core.bin: $(IMAGE)/core.elf
	$(MOS)/llvm-nm $< | sort -u > $(IMAGE)/core.sym
	$(MOS)/llvm-objcopy -O binary $< $@

# The example hosts of 6502/host and a disk with them and the core, for the default addresses. Needed: mos-c64-clang
# of the llvm-mos SDK (CC64=), and petcat and c1541 of VICE. LOAD"EXAMPLE",8 or LOAD"BASIC",8, then RUN.
# test/vice_check.py runs both.
CC64 ?= mos-c64-clang
.PHONY: hosts
hosts: $(IMAGE)/hosts.d64

# As the KERNAL loads it: the address first, low byte 0.
$(IMAGE)/core.prg: $(IMAGE)/core.bin
	{ printf "\\000\\$$(printf %03o $$(($(BASE) / 256)))"; cat $<; } > $@.tmp && mv $@.tmp $@

# The linker reads fits.ld too, and says so if program and variables reach the core. The two -l keep the zero page of
# BASIC and return to it at the end; without them a C64 program of llvm-mos ends in a loop.
$(IMAGE)/example.prg: $(ASM)/host/example.c $(ASM)/include/caissa_core.h Makefile $(IMAGE)/variables
	echo 'ASSERT(__heap_start <= $(BASE), "example.c is too long: it reaches the core")' > $(IMAGE)/fits.ld
	$(CC64) -Os -Wall -Wextra -mlto-zp=0 -DCAISSA_BASE=$(BASE) -I$(ASM)/include $< $(IMAGE)/fits.ld \
	    -l:save-basic.o -lexit-custom -o $@

$(IMAGE)/basic.prg: $(ASM)/host/example.bas
	petcat -w2 -f -o $@ -- $<

$(IMAGE)/hosts.d64: $(IMAGE)/example.prg $(IMAGE)/basic.prg $(IMAGE)/core.prg
	c1541 -format "caissa core,64" d64 $@ -write $< example -write $(IMAGE)/basic.prg basic \
	    -write $(IMAGE)/core.prg core

# shadow is for an image with TT_KB=4; its table is the model's, so the other sizes have their own.
SHADOWS := build/6502/shadow build/6502/shadow-tt0 build/6502/shadow-tt2
build/6502/shadow-tt0: TABLE := $(SIZE_tt0)
build/6502/shadow-tt2: TABLE := $(SIZE_tt256)
# core_sim runs the finished core beside a model of the same sizes: -small with 330 moves of storage.
CORE_SIMS := build/6502/core_sim build/6502/core_sim-tt0 build/6502/core_sim-tt2 build/6502/core_sim-small
build/6502/core_sim-tt0: TABLE := $(SIZE_tt0)
build/6502/core_sim-tt2: TABLE := $(SIZE_tt256)
build/6502/core_sim-small: TABLE := $(SIZE_s330)
SIM := 6502/sim/nmos6502.c ../tools/fast6502_bridge/cpu6502.c
# The core has the network of curve, so shadow is built with it whatever EVAL is.
ifeq ($(EVAL),curve)
# search.c with other names for the static functions that shadow wraps, where they are defined.
SHADOWED := is_quiet|take_best_capture|wins_too_little|find_best_quiet|add_history|halve_history|table_entry|table_store|evaluate|has_room|has_piece|fifty_out_of_reach
build/6502/search_for_shadow.c: model/search.c Makefile
	@mkdir -p $(@D)
	sed -E -e 's/^(static [a-zA-Z0-9_]+ \*?)($(SHADOWED))\(/\1model_\2(/' \
	    -e 's/^\} TableEntry;$$/& static TableEntry *table_entry(uint32_t, uint8_t *, bool *);/' \
	    $< > $@.tmp && mv $@.tmp $@
$(SHADOWS): 6502/sim/shadow.c 6502/sim/state.h 6502/sim/nmos6502.h ../tools/fast6502_bridge/cpu6502.h $(SIM) \
                   model/main.c build/6502/search_for_shadow.c $(MODEL_DEPS)
	$(CC) $(CFLAGS) $(INCLUDES) -Ibuild/6502 -I../tools/fast6502_bridge $(TABLE) $< $(SIM) $(SOURCE).c -o $@
$(CORE_SIMS): 6502/sim/core_sim.c 6502/sim/state.h 6502/sim/nmos6502.h ../tools/fast6502_bridge/cpu6502.h $(SIM) \
              model/main.c $(MODEL_DEPS)
	$(CC) $(CFLAGS) $(INCLUDES) -I../tools/fast6502_bridge $(TABLE) $< $(SIM) $(SOURCE).c -o $@
else
$(CORE_SIMS): FORCE
	@$(MAKE) --no-print-directory EVAL=curve $@
$(SHADOWS): FORCE
	@$(MAKE) --no-print-directory EVAL=curve $@
endif

# test and test-san run every C test with the default and test_eval with the others,
# whatever EVAL is, side by side. c-test runs every C test with EVAL.
OTHERS := $(filter-out $(DEFAULT),seed hand net8 net16 curve)
SHARED := $(FC) build/keycolossus build/chesscard build/hash_keys.h       # made first, or both would make them

.PHONY: build default-model test test-san c-test c-test-san
build: $(FC) $(B)/model $(C_TESTS)

# Makes the model with the default evaluation, whatever EVAL is, and prints its path.
default-model:
	@$(MAKE) -s --no-print-directory EVAL=$(DEFAULT) build/$(DEFAULT)/model
	@echo build/$(DEFAULT)/model

$(FC): ../tools/fastcolossus/fastcolossus.c ../tools/fast6502_bridge/cpu6502.c
	$(CC) -O2 -I ../tools/fast6502_bridge $^ -o $@

# Colossus with a keyboard, for the matches in which it thinks on our time.
build/keycolossus: match/keycolossus.c ../tools/fastcolossus/fastcolossus.c ../tools/fast6502_bridge/cpu6502.c
	@mkdir -p build
	$(CC) -O2 -I ../tools/fast6502_bridge $< ../tools/fast6502_bridge/cpu6502.c -o $@

# The Final ChessCard; its ROM is looked for in CHESSCARD_ROMS, see match/chesscard.py.
build/chesscard: match/chesscard.c match/g65sc02.h
	@mkdir -p build
	$(CC) -O2 -std=c99 -Wall -Wextra $< -o $@

build/gen_hash: model/gen_hash.c
	@mkdir -p build
	$(CC) $(CFLAGS) $< -o $@

build/hash_keys.h: build/gen_hash
	build/gen_hash > $@.tmp && mv $@.tmp $@

$(B)/model: model/main.c $(MODEL_DEPS)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(INCLUDES) $< $(MODEL) -o $@

$(B)/test_%: test/test_%.c test/oracle.h $(MODEL_DEPS)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(INCLUDES) $< $(MODEL) -o $@

$(B)/san_test_%: test/test_%.c test/oracle.h $(MODEL_DEPS)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(SANITIZE) $(INCLUDES) $< $(MODEL) -o $@

$(B)/test_search-%: test/test_search.c test/oracle.h $(MODEL_DEPS)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(SIZE_$*) $(INCLUDES) $< $(MODEL) -o $@

$(B)/san_test_search-%: test/test_search.c test/oracle.h $(MODEL_DEPS)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(SANITIZE) $(SIZE_$*) $(INCLUDES) $< $(MODEL) -o $@

# test_search includes search.c itself.
$(B)/test_search $(B)/san_test_search $(SIZES:%=$(B)/test_search-%) \
    $(SIZES:%=$(B)/san_test_search-%): MODEL := $(filter-out model/search.c,$(MODEL))

# Sizes the model does not allow must not compile.
.PHONY: size-limits
size-limits: build/hash_keys.h
	@for bad in TT_ENTRIES=128 TT_ENTRIES=1024 STORAGE_MOVES=320; do \
	    $(CC) $(CFLAGS) $(INCLUDES) -D$$bad -fsyntax-only model/search.c 2>&1 \
	        | grep -q "error.*$${bad%=*} must be" || { echo "$$bad compiled" >&2; exit 1; }; \
	done

test: $(SHARED)
	@$(MAKE) --no-print-directory -j4 c-test-of-default $(OTHERS:%=eval-test-of-%)
	$(PY) -m pytest test -q

# Whole searches of the 6502 core, through its jump table, and of the model: 1,200 positions twice, the second
# time with a callback, then once each with tables of 0 and 2 KB; what a node costs; what is reported after each
# iteration; and texts for set_fen.
# With 8 processes, or WORKERS of them: about 3 min 25 s with 18 on a Ryzen 3900X.
# core-speed: how many nodes it reaches in the time of a move.
.PHONY: test-exact core-speed
test-exact: $(SHARED)
	$(PY) test/exact.py
core-speed: $(SHARED)
	$(PY) test/exact.py measure

c-test-of-default:
	@$(MAKE) --no-print-directory c-test EVAL=$(DEFAULT)

c-test-san-of-default:
	@$(MAKE) --no-print-directory c-test-san EVAL=$(DEFAULT)

eval-test-of-%:
	@$(MAKE) --no-print-directory EVAL=$* build/$*/test_eval
	@build/$*/test_eval

eval-test-san-of-%:
	@$(MAKE) --no-print-directory EVAL=$* build/$*/san_test_eval
	@build/$*/san_test_eval

c-test: build $(C_TESTS:$(B)/%=run-%) size-limits

test-san: $(SHARED)
	@$(MAKE) --no-print-directory -j4 c-test-san-of-default $(OTHERS:%=eval-test-san-of-%)

c-test-san: $(C_TESTS:$(B)/%=run-san_%)

run-%: $(B)/%
	@$<

# By name, never a pattern or a directory: matches, training data and images made with IMAGE= are in build/ too.
.PHONY: clean
clean:
	rm -f $(FC) build/gen_hash build/hash_keys.h build/keycolossus build/chesscard
	rm -f $(foreach e,$(DEFAULT) $(OTHERS),$(addprefix build/$(e)/,model run_timing tables.inc \
	    $(notdir $(C_TESTS)) $(patsubst $(B)/%,san_%,$(C_TESTS)) \
	    kernel.o kernel.elf kernel.bin kernel.sym kernel.size))
	rm -f $(CORE_OBJECTS) $(SHADOWS) $(CORE_SIMS) build/6502/search_for_shadow.c $(addprefix $(IMAGE)/,variables \
	    gen_tables tables.s constants.inc core.elf core.bin core.sym core.prg fits.ld example.prg example.prg.elf \
	    basic.prg hosts.d64)
