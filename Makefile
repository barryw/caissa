# Caissa, a chess engine in 6502 assembly for the Commodore 64. `make` lists what there is to make; all of it goes to
# build/. With -j it is quicker.
#
# Needed from outside the repository:
# - A C compiler, gcc or clang (CC=); the tests in Python call it as cc.
# - llvm-mos, for the engine (MOS= is its bin directory).
# - Python 3 with chess, numpy and pytest, for the tests, the matches and training (PY=).
# - mos-c64-clang of the llvm-mos SDK (CC64=, or in the PATH, or beside llvm-mos), for the chess game and the example hosts,
#   and VICE: petcat, c1541 and x64sc.
# - To run Colossus, in matches and in the tests that play it: two memory snapshots of it, which are not in the
#   repository. docs/colossus.md says how to make them. Without them its tests are skipped.
#   Optional: the C64 character ROM, chargen-901225-01.bin of VICE, looked for in ~/Git/vice-macos/vice/data/C64/ or at
#   FC_CHARGEN=/path/to/file. It only draws the pieces: moves and cycle counts were the same without it.
# - To run The Final ChessCard: CHESSCARD_ROMS=/path/to/directory with its program ROMs (32 KB files, known by
#   their SHA-1, see tools/match/chesscard.py). Without it the tests that play it are skipped.
# - To run the Mephisto MM V: MM5_ROM=/path/to/directory with its program ROM (32 KB, v5.1, known by its SHA-1, see
#   tests/test_mm5.py). Without it the tests that play it are skipped.
# - acme, ca65 and KickAssembler (KICKASS=/path/to/KickAss.jar, and java): without one of them its include file is only
#   compared, not assembled. `make release` and the game for the Plus/4 need acme.
# - sim6502, the test tool of tests/sim6502, or docker for it: only `make test-sim6502` asks for it.
# - Stockfish, to make openings (tools/match/make_openings.py) and for matches against `stockfish:ELO`;
#   without it one test is skipped.
PY ?= python3
PETCAT ?= petcat
C1541 ?= c1541
X64SC ?= x64sc
XPLUS4 ?= xplus4
CC64 ?= $(or $(shell command -v mos-c64-clang),$(MOS)/mos-c64-clang)
# What Python keeps for itself would else lie beside the sources.
export PYTHONPYCACHEPREFIX := $(CURDIR)/build/pycache
# A test that runs for TEST_LIMIT seconds hangs: the run ends there and prints where it stood. The longest takes one minute.
TEST_LIMIT := 900
PYTEST = $(PY) -m pytest -q -o "cache_dir=$(CURDIR)/build/pytest" \
    -o faulthandler_timeout=$(TEST_LIMIT) -o faulthandler_exit_on_timeout=true

# $(call NEED,PROGRAM,what it is)
NEED = @command -v $(1) >/dev/null || { echo "$(1) is missing: $(2)" >&2; exit 1; }

.DEFAULT_GOAL := help
.PHONY: help
help:           ## this list
	@echo "make TARGET, more in the Makefile and docs/INTEGRATION.md:"
	@awk -F ':.*## ' '/^[a-z0-9-]+:.*## / { printf "  %-14s %s\n", $$1, $$2 }' Makefile

FC := build/fastcolossus
# _DEFAULT_SOURCE: with c99 alone the C library of Linux hides getline and strdup.
CFLAGS ?= -O2
CFLAGS += -std=c99 -D_DEFAULT_SOURCE -Wall -Wextra
SANITIZE := -fsanitize=address,undefined -fno-sanitize-recover=all

# The evaluation of the model and of the engine: curve, the network, or classic, which has none: docs/CLASSIC-DESIGN.md.
EVAL := curve
EVALS := curve classic
ifneq ($(words $(EVAL))$(filter $(EVALS),$(EVAL)),1$(EVAL))
$(error EVAL is curve or classic, not '$(EVAL)')
endif
# The model in C and its tests go here.
B := build/$(EVAL)
INCLUDES := -Imodel -Ibuild
MODEL := model/position.c model/moves.c model/search.c model/eval_$(EVAL).c
MODEL_DEPS := $(MODEL) model/$(EVAL)_weights.h model/position.h model/moves.h model/search.h model/eval.h \
              build/hash_keys.h
ifeq ($(EVAL),classic)
INCLUDES += -DEVAL_CLASSIC
MODEL_DEPS += model/eval_classic.h
endif
CLASSIC := $(if $(filter classic,$(EVAL)),1,0)
# The engine and what runs it in the simulator go here.
SIMS := $(if $(filter 1,$(CLASSIC)),build/classic/6502,build/6502)
# test_search is also built with other table and move storage sizes.
SIZES := tt0 tt256 tt1536 s330
SIZE_tt0 := -DTT_ENTRIES=0
SIZE_tt256 := -DTT_ENTRIES=256
SIZE_tt1536 := -DTT_ENTRIES=1536
SIZE_s330 := -DSTORAGE_MOVES=330
C_TESTS := $(B)/test_position $(B)/test_moves $(B)/test_eval \
           $(B)/test_search $(SIZES:%=$(B)/test_search-%)

MOS ?= $(HOME)/Git/llvm-mos/build/bin
export MOS X64SC XPLUS4

# The 6502 core: core.bin and core.sym in IMAGE, build/6502, with EVAL=classic build/classic/6502. BASE, WORK, TT and ZP place it (numbers as
# 0x2000; the first three begin a page), TT_KB is 0, 2 or 4 (or 12, see src/table.s), and BOOK=1 adds the opening book, src/book.bin,
# which tools/train/make_book.py makes. Left out, WORK is the first page after the image, with the room that it has to
# grow, and TT the first after WORK: with the book that is too high for a BASE over 0x1800. src/link.ld checks that all
# of it lies in RAM that is free, and nothing twice; ROMS=0 is for a host that switches BASIC and KERNAL out while the core runs.
#   make image build/6502/shadow
#   build/6502/shadow build/6502/core tests/positions.txt 1750
BASE := 0x2000
BOOK := 0
WORK := $(shell printf '0x%04X' $$(($(BASE) + 0x6000 + $(BOOK) * 0x800)))
TT := $(shell printf '0x%04X' $$(($(WORK) + 0x1000)))
TT_KB := 4
ZP := 0x02
ROMS := 1
STORAGE_MOVES := $(if $(filter 1,$(CLASSIC)),431,448)
ASM := src
IMAGE := $(SIMS)
VERSION := $(shell cat VERSION)
CORE_VARIABLES := $(foreach v,BASE WORK TT TT_KB ZP BOOK ROMS STORAGE_MOVES CLASSIC,--defsym=$(v)=$($(v))) \
    $(join --defsym=VERSION_MAJOR= --defsym=VERSION_MINOR= --defsym=VERSION_PATCH=,$(subst ., ,$(VERSION)))
CORE_OBJECTS := $(patsubst %,$(IMAGE)/%.o,attack moves position $(if $(filter 1,$(CLASSIC)),eval_classic,eval) exchange table bareking search api fen game book tables)

.PHONY: image FORCE needs-curve
# For what has one place in build/, whatever the evaluation, and is made of the network's engine.
needs-curve:
	@test $(EVAL) = curve || { echo "there is none with EVAL=$(EVAL) yet" >&2; exit 1; }
image: $(IMAGE)/core.bin          ## the engine, build/6502/core.bin, and its symbols, core.sym; BASE, TT_KB and others place it

# Changes when a variable does, so that the image is built again. A second later, for make 3.81 of macOS compares
# whole seconds: what was built in this one would pass for newer.
$(IMAGE)/variables: FORCE
	@mkdir -p $(@D)
	@echo '$(CORE_VARIABLES)' | cmp -s - $@ || { test ! -e $@ || sleep 1; echo '$(CORE_VARIABLES)' > $@; }

$(IMAGE)/gen_tables: $(ASM)/gen_tables.c model/$(EVAL)_weights.h $(if $(filter 1,$(CLASSIC)),model/classic_tables.h model/eval_classic.h) build/hash_keys.h
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(INCLUDES) $< -o $@

$(IMAGE)/tables.s: $(IMAGE)/gen_tables
	$< tables > $@.tmp && mv $@.tmp $@
$(IMAGE)/constants.inc: $(IMAGE)/gen_tables
	$< constants > $@.tmp && mv $@.tmp $@

$(IMAGE)/%.o: $(ASM)/%.s $(ASM)/layout.inc $(IMAGE)/constants.inc $(IMAGE)/variables
	$(ASSEMBLE)
$(IMAGE)/table.o: $(ASM)/table_12k.inc
$(IMAGE)/book.o: $(ASM)/book.bin $(ASM)/book_classic.bin
$(IMAGE)/tables.o: $(IMAGE)/tables.s $(IMAGE)/variables
	$(ASSEMBLE)

# Without --mos-force-pcrel-reloc, llvm-mc cuts the distance of a branch that is too long and
# says nothing; with it the linker refuses. -g changes no byte of the image: core.elf says for every instruction from which
# line it is, and `make coverage` goes by that.
define ASSEMBLE
@test -x $(MOS)/llvm-mc && test -x $(MOS)/ld.lld || \
    { echo "the 6502 core needs the llvm-mos toolchain, not found in $(MOS)" >&2; exit 1; }
$(MOS)/llvm-mc -g -triple=mos -mcpu=mos6502x --mos-force-pcrel-reloc -filetype=obj \
    -I$(ASM) -I$(IMAGE) $(CORE_VARIABLES) $< -o $@
endef

$(IMAGE)/core.elf: $(CORE_OBJECTS) $(ASM)/link.ld
	$(MOS)/ld.lld $(CORE_VARIABLES) -T $(ASM)/link.ld $(CORE_OBJECTS) -o $@

# The symbols without -g: layout.inc defines its names in every object.
# By address, then by name, the same in every language: the simulators say the first of the names of an address.
$(IMAGE)/core.bin: $(IMAGE)/core.elf
	$(MOS)/llvm-nm $< | LC_ALL=C sort -u -k1,1 -k3,3 -k2,2 > $(IMAGE)/core.sym
	$(MOS)/llvm-objcopy -O binary $< $@

# The image as a file that can be placed at load time, by tools/place.py or in the C64 by place.bin: see tools/relocatable.py.
# It takes six links, whose addresses are these whatever BASE is; BOOK and TT_KB are those of the command line. The first
# is the one that the table is made from, and the others change BASE, WORK, TT, ZP, and all four.
.PHONY: relocatable
relocatable: $(IMAGE)/caissa.rel $(IMAGE)/place.bin     ## the engine to be placed when it is loaded, build/6502/caissa.rel, and the 6502 routine for it
LINKS := usual base work tt zp all
LINK_usual := BASE=0x2000 WORK=0x8800 TT=0xC000 ZP=0x02
LINK_base := BASE=0x1300 WORK=0x8800 TT=0xC000 ZP=0x02
LINK_work := BASE=0x2000 WORK=0x0A00 TT=0xC000 ZP=0x02
LINK_tt := BASE=0x2000 WORK=0x8800 TT=0x0B00 ZP=0x02
LINK_zp := BASE=0x2000 WORK=0x8800 TT=0xC000 ZP=0x6D
LINK_all := BASE=0x3700 WORK=0x1500 TT=0x2500 ZP=0xA7

$(IMAGE)/caissa.rel: $(CORE_OBJECTS) $(ASM)/link.ld tools/relocatable.py tools/place.py
	rm -rf "$(IMAGE)/links"
	$(foreach link,$(LINKS),mkdir -p $(IMAGE)/links/$(link) && \
	    cp -p $(addprefix $(IMAGE)/,gen_tables tables.s constants.inc) $(IMAGE)/links/$(link) && \
	    $(MAKE) image IMAGE=$(IMAGE)/links/$(link) $(LINK_$(link)) &&) true
	$(PY) tools/relocatable.py $@ $(LINKS:%=$(IMAGE)/links/%/core)
	rm -rf "$(IMAGE)/links"

$(IMAGE)/place.o: CORE_VARIABLES :=
$(IMAGE)/place.o: tools/place.s
	@mkdir -p $(@D)
	$(ASSEMBLE)
$(IMAGE)/place.bin: $(IMAGE)/place.o
	$(MOS)/ld.lld --oformat=binary --image-base=0 -Ttext=0 -e 0 $< -o $@

# The numbers of the interface for assemblers: caissa.a for ACME, caissa.asm for KickAssembler, caissa.inc for ca65.
.PHONY: headers
headers: $(IMAGE)/caissa.a      ## the interface for ACME, KickAssembler and ca65, build/6502/caissa.*; that for C is in src/include
$(IMAGE)/caissa.a: $(ASM)/include/caissa_core.h tools/headers.py
	@mkdir -p $(@D)
	$(PY) tools/headers.py $< $(@D)

# The suites of tests/sim6502, for sim6502 (https://github.com/barryw/sim6502), the engine placed by tools/place.py where
# PLACE_... says: BASE WORK TT ZP. build/sim6502/PLACE has all that a run needs.
SUITE_PLACES := usual low apart
PLACE_usual := 0x2000 0x8000 0x9000 0x02
PLACE_low := 0x1000 0x7000 0x8000 0x02
PLACE_apart := 0x3000 0xC000 0x1000 0x78
SUITE_FILES := core.bin host.bin host.sym caissa.6502
SUITES := $(foreach place,$(SUITE_PLACES),$(SUITE_FILES:%=build/sim6502/$(place)/%))
HOST_VARIABLES = $(join --defsym=CAISSA_BASE= --defsym=WORK= --defsym=TT= --defsym=ZP=,$(PLACE_$*))

build/sim6502/%/core.bin: $(IMAGE)/caissa.rel tools/place.py Makefile
	@mkdir -p $(@D)
	$(PY) tools/place.py $< $@ $(PLACE_$*)
build/sim6502/caissa.i: $(IMAGE)/caissa.a
	@mkdir -p $(@D)
	sed 's/\$$/0x/g' $(IMAGE)/caissa.inc > $@
build/sim6502/%/host.o: ASM := build/sim6502
build/sim6502/%/host.o: CORE_VARIABLES = $(HOST_VARIABLES)
build/sim6502/%/host.o: tests/sim6502/host.s build/sim6502/caissa.i Makefile
	@mkdir -p $(@D)
	$(ASSEMBLE)
build/sim6502/%/host.elf: build/sim6502/%/host.o
	$(MOS)/ld.lld --image-base=0 -Ttext=0x0800 -e 0 $< -o $@
build/sim6502/%/host.bin: build/sim6502/%/host.elf
	$(MOS)/llvm-objcopy -O binary $< $@
# The symbols as KickAssembler writes them, which is how sim6502 reads them.
build/sim6502/%/host.sym: build/sim6502/%/host.elf
	$(MOS)/llvm-nm $< | awk '{ print ".label " $$3 "=$$" $$1 }' > $@
build/sim6502/%/caissa.6502: tests/sim6502/caissa.6502
	@mkdir -p $(@D)
	cp $< $@

# $(call FITS,PROGRAM) is for the linker: a program in C lies below the engine, and has what is from $$C000 to $$CFFF for its
# log and its stack. So neither the working memory nor the table may be there.
FITS = echo 'ASSERT(__heap_start <= $(BASE), "$(1) is too long: it reaches the engine")' \
    'ASSERT($(WORK) + 4096 <= 0xC000 && ($(TT_KB) == 0 || $(TT) + $(TT_KB) * 1024 <= 0xC000), "WORK and TT must end at 0xC000 or below: $(1) has its stack there")'

# The example hosts of examples/ and a disk with them and the core, for the default addresses. Needed: mos-c64-clang
# of the llvm-mos SDK (CC64=), and petcat and c1541 of VICE. LOAD"EXAMPLE",8 or LOAD"BASIC",8, then RUN.
# tests/vice_check.py runs both.
.PHONY: hosts
hosts: $(IMAGE)/hosts.d64       ## the example hosts in C and BASIC with the engine on a disk, build/6502/hosts.d64

# As the KERNAL loads it: the address first, low byte 0.
$(IMAGE)/core.prg: $(IMAGE)/core.bin
	{ printf "\\000\\$$(printf %03o $$(($(BASE) / 256)))"; cat $<; } > $@.tmp && mv $@.tmp $@

# The linker reads fits.ld too, and says so if program and variables reach the core. The two -l keep the zero page of
# BASIC and return to it at the end; without them a C64 program of llvm-mos ends in a loop.
$(IMAGE)/example.prg: examples/example.c $(ASM)/include/caissa_core.h Makefile $(IMAGE)/variables
	$(call NEED,$(CC64),it is part of the llvm-mos SDK)
	$(call FITS,example.c) > $(IMAGE)/fits.ld
	$(CC64) -Os -Wall -Wextra -mlto-zp=0 -DCAISSA_BASE=$(BASE) -I$(ASM)/include $< $(IMAGE)/fits.ld \
	    -l:save-basic.o -lexit-custom -o $@

$(IMAGE)/basic.prg: examples/example.bas
	$(call NEED,$(PETCAT),it is part of VICE)
	@mkdir -p $(@D)
	$(PETCAT) -w2 -f -o $@ -- $<

$(IMAGE)/hosts.d64: $(IMAGE)/example.prg $(IMAGE)/basic.prg $(IMAGE)/core.prg
	$(call NEED,$(C1541),it is part of VICE)
	$(C1541) -format "caissa core,64" d64 $@ -write $< example -write $(IMAGE)/basic.prg basic \
	    -write $(IMAGE)/core.prg core

# The chess game, one file with the engine in it. Program and engine are put together here: the address in the file is $0801,
# and zeros fill the room between them.
.PHONY: game run test-game
game: $(IMAGE)/chess.prg        ## a plain game of chess on the engine, build/6502/chess.prg
run:            ## play it in VICE
	$(call NEED,$(X64SC),VICE)
	$(MAKE) game
	$(X64SC) -autostartprgmode 1 -autostart $(IMAGE)/chess.prg
PICTURES := start middle thinking promotion mate
test-game: has-python            ## the game in VICE, PAL and NTSC, played by keys and screen; pictures in build/chess
	$(call NEED,$(X64SC),VICE)
	$(PYTEST) tests/vice_chess.py

# The same image on a Plus/4: the game of examples/game.a, and a program that lets the engine think, for test-plus4.
.PHONY: game-plus4 smoke-plus4 test-plus4
game-plus4: build/plus4/caissa.d64      ## a game of chess on a Plus/4 with 64 KB, build/plus4/chess.prg, and a disk with it
smoke-plus4: build/plus4/smoke.prg      ## the engine alone on a Plus/4, without a game, build/plus4/smoke.prg
build/plus4/chess.prg: platforms/plus4/game.a examples/game.a $(IMAGE)/core.bin $(IMAGE)/caissa.a
	$(call NEED,acme,the assembler ACME)
	@mkdir -p $(@D)
	acme -I $(IMAGE) -I examples -f cbm -l $(@D)/chess.labels -o $@ $<
build/plus4/caissa.d64: build/plus4/chess.prg
	$(call NEED,$(C1541),it is part of VICE)
	$(C1541) -format "caissa plus4,64" d64 $@ -write $< chess
build/plus4/smoke.prg: platforms/plus4/smoke.a $(IMAGE)/core.bin $(IMAGE)/caissa.a
	$(call NEED,acme,the assembler ACME)
	@mkdir -p $(@D)
	acme -I $(IMAGE) -f cbm -o $@ $<
test-plus4: has-python smoke-plus4 game-plus4 $(CORE_SIMS)       ## it runs in VICE, PAL and NTSC, and has to answer as the simulator does
	$(call NEED,$(XPLUS4),VICE)
	$(PYTEST) tests/vice_plus4.py

$(IMAGE)/chess-alone.prg: examples/chess/chess.c $(ASM)/include/caissa_core.h Makefile $(IMAGE)/variables
	$(call NEED,$(CC64),it is part of the llvm-mos SDK)
	@mkdir -p $(@D)
	$(call FITS,chess.c) > $(IMAGE)/fits-chess.ld
	$(CC64) -Oz -Wall -Wextra -mlto-zp=0 -DCAISSA_BASE=$(BASE) -I$(ASM)/include $< $(IMAGE)/fits-chess.ld -o $@
$(IMAGE)/chess.prg: $(IMAGE)/chess-alone.prg $(IMAGE)/core.bin
	{ cat $<; head -c $$(($(BASE) - 0x0801 + 2 - $$(wc -c < $<))) /dev/zero; cat $(IMAGE)/core.bin; } > $@.tmp && mv $@.tmp $@

# The tournament program with its own image of the engine: with the book, BASIC switched out, and a zero page that leaves the
# compiler's alone. examples/tournament/tournament.c has the map of the memory.
.PHONY: tournament
TOURNAMENT := $(if $(filter 1,$(CLASSIC)),build/classic/tournament,build/tournament)
# The tests take caissa.prg, for which no VICE is needed.
TOURNAMENT_FILE := caissa.d64
tournament:     ## a game by hand with clocks and main lines to watch, build/tournament/caissa.d64; docs/TOURNAMENT.md
	$(MAKE) $(TOURNAMENT)/$(TOURNAMENT_FILE) IMAGE=$(TOURNAMENT) BOOK=1 ROMS=0 BASE=0x4400 WORK=0xAC00 ZP=0x22 \
	    $(if $(filter 1,$(CLASSIC)),TT=0xC000 TT_KB=12,TT=0xBC00 TT_KB=4)
$(TOURNAMENT)/places.h: examples/tournament/places.sh $(TOURNAMENT)/core.bin
	sh $< $(TOURNAMENT)/core.sym > $@.tmp && mv $@.tmp $@
$(TOURNAMENT)/alone.prg: examples/tournament/tournament.c examples/tournament/line.h $(TOURNAMENT)/places.h $(ASM)/include/caissa_core.h Makefile
	$(call NEED,$(CC64),it is part of the llvm-mos SDK)
	echo 'ASSERT(__heap_start <= $(BASE), "tournament.c is too long: it reaches the engine")' '__stack = 0x0800;' > $(TOURNAMENT)/fits.ld
# For size. No function of it runs twice at a time, though the hook runs in the middle of a command.
	$(CC64) -Oz -Wall -Wextra -mlto-zp=0 -fnonreentrant -fno-inline-functions -Wl,-mllvm,-enable-machine-outliner=always \
	    -DCAISSA_BASE=$(BASE) -DCLASSIC=$(CLASSIC) -DTT_KB=$(TT_KB) -I$(ASM)/include -I$(TOURNAMENT) $< $(TOURNAMENT)/fits.ld -o $@
$(TOURNAMENT)/caissa.prg: $(TOURNAMENT)/alone.prg $(TOURNAMENT)/core.bin
	{ cat $<; head -c $$(($(BASE) - 0x0801 + 2 - $$(wc -c < $<))) /dev/zero; cat $(TOURNAMENT)/core.bin; } > $@.tmp && mv $@.tmp $@
$(TOURNAMENT)/caissa.d64: $(TOURNAMENT)/caissa.prg
	$(call NEED,$(C1541),it is part of VICE)
	$(C1541) -format "caissa,64" d64 $@ -write $< caissa

# What a release has, in build/release, as .tar.gz and .zip: see tools/release.py. The same bytes wherever the same tools make it.
# The engine with the book is built beside; with it the table has no room under the BASIC ROM and lies at $$C000.
RELEASE := build/release
.PHONY: version release bump
version:        ## the version, the commit and the hash of the engine's image
	@$(MAKE) -s image
	@echo "Caissa $(VERSION)"
	@echo "commit $$(git describe --always --dirty --exclude='*' --abbrev=40 2>/dev/null || echo unknown)"
	@$(PY) -c 'import hashlib, sys; print("image ", hashlib.sha256(open(sys.argv[1], "rb").read()).hexdigest())' $(IMAGE)/core.bin
bump:           ## the next version from the commits, committed and tagged, on main; `git push --follow-tags` publishes it
	@command -v cog >/dev/null || { echo "cog is not here: https://docs.cocogitto.io" >&2; exit 1; }
	cog bump --auto --annotated "Caïssa {{version}}"
release:        ## the archives for a release, build/release/caissa-VERSION.tar.gz and .zip
	$(MAKE) image relocatable headers game build/plus4/chess.prg $(IMAGE)/core.prg BOOK=0
	$(MAKE) image relocatable $(RELEASE)/book/core.prg BOOK=1 TT=0xC000 IMAGE=$(RELEASE)/book
	$(PY) tools/release.py $(IMAGE) $(RELEASE)/book $(RELEASE)
	rm -rf "$(RELEASE)/book"

# shadow is for an image with TT_KB=4; its table is the model's, so the other sizes have their own.
SHADOWS := $(SIMS)/shadow $(SIMS)/shadow-tt0 $(SIMS)/shadow-tt2 $(SIMS)/shadow-tt12
$(SIMS)/shadow-tt0: TABLE := $(SIZE_tt0)
$(SIMS)/shadow-tt2: TABLE := $(SIZE_tt256)
$(SIMS)/shadow-tt12: TABLE := $(SIZE_tt1536)
# core_sim runs the finished core beside a model of the same sizes: -small with 330 moves of storage.
CORE_SIMS := $(SIMS)/core_sim $(SIMS)/core_sim-tt0 $(SIMS)/core_sim-tt2 $(SIMS)/core_sim-tt12 $(SIMS)/core_sim-small
$(SIMS)/core_sim-tt0: TABLE := $(SIZE_tt0)
$(SIMS)/core_sim-tt2: TABLE := $(SIZE_tt256)
$(SIMS)/core_sim-tt12: TABLE := $(SIZE_tt1536)
$(SIMS)/core_sim-small: TABLE := $(SIZE_s330)
SIM := tools/sim/nmos6502.c tools/sim/cpu6502.c
ifeq ($(CLASSIC),1)
MODEL_DEPS += model/classic_tables.h
endif
# search.c with other names for the static functions that shadow wraps, where they are defined.
SHADOWED := is_quiet|take_best_capture|wins_too_little|find_best_quiet|add_history|halve_history|table_entry|table_store|evaluate|has_room|has_piece|fifty_out_of_reach$(if $(filter 1,$(CLASSIC)),|evaluate_near)
$(SIMS)/search_for_shadow.c: model/search.c Makefile
	@mkdir -p $(@D)
	sed -E -e 's/^(static [a-zA-Z0-9_]+ \*?)($(SHADOWED))\(/\1model_\2(/' \
	    -e 's/^\} TableEntry;$$/& static TableEntry *table_entry(uint32_t, uint8_t *, bool *);/' \
	    $< > $@.tmp && mv $@.tmp $@
$(SHADOWS): tools/sim/shadow.c tools/sim/state.h tools/sim/nmos6502.h tools/sim/cpu6502.h $(SIM) \
                   model/main.c $(SIMS)/search_for_shadow.c $(MODEL_DEPS)
	$(CC) $(CFLAGS) $(INCLUDES) -I$(SIMS) -Itools/sim $(TABLE) $< $(SIM) $(if $(filter 0,$(CLASSIC)),model/eval_curve.c) -o $@
$(CORE_SIMS): tools/sim/core_sim.c tools/sim/state.h tools/sim/nmos6502.h tools/sim/cpu6502.h $(SIM) \
              model/main.c $(MODEL_DEPS)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(INCLUDES) -Itools/sim $(TABLE) $< $(SIM) model/eval_$(EVAL).c -o $@

# What the evaluation of Classic costs on the 6502, with a pawn cache of 32 and of 64 entries: as it says itself, with
#   build/classic/timing-32 build/classic/kernel-32 tests/positions.txt 4100
KERNEL := build/classic
KERNELS := $(KERNEL)/timing-32 $(KERNEL)/timing-64 $(KERNEL)/kernel-32.bin $(KERNEL)/kernel-64.bin
.PHONY: kernels
kernels: $(KERNELS)     ## the evaluation of Classic for the 6502, and the program that times it
CLASSIC_DEPS := model/eval_classic.c model/eval_classic.h model/classic_tables.h model/classic_weights.h
$(KERNEL)/timing-%: tools/sim/classic_timing.c model/main.c tools/sim/cpu6502.c tools/sim/cpu6502.h $(MODEL_DEPS) $(CLASSIC_DEPS)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(INCLUDES) -DEVAL_CLASSIC -DCACHE_ENTRIES=$* -Itools/sim $< tools/sim/cpu6502.c $(filter-out model/eval_%.c,$(MODEL)) -o $@
$(KERNEL)/kernel-%.elf: tools/sim/classic.s $(KERNEL)/timing-%
	@mkdir -p $(@D)/$*
	$(KERNEL)/timing-$* tables > $(@D)/$*/tables.inc
	$(MOS)/llvm-mc -triple=mos -mcpu=mos6502 -filetype=obj --defsym=ENTRIES=$* -I$(@D)/$* $< -o $(@D)/$*/kernel.o
	$(MOS)/ld.lld --image-base=0 -e 0 --section-start=.text=0x0800 --section-start=.rodata=0x1800 \
	    --section-start=.work=0x6000 --section-start=.shared=0x7000 --section-start=.position=0x8000 $(@D)/$*/kernel.o -o $@
$(KERNEL)/kernel-%.bin: $(KERNEL)/kernel-%.elf
	$(MOS)/llvm-nm -g $< > $(KERNEL)/kernel-$*.sym
	$(MOS)/llvm-objcopy -O binary $< $@

release build/plus4/chess.prg build/plus4/smoke.prg $(SUITES): | needs-curve

TOOLS := $(FC) build/keycolossus build/chesscard build/mm5        # what the tests in Python play with

.PHONY: all
all: image $(B)/model $(SHADOWS) $(CORE_SIMS) $(TOOLS)   ## the engine, its model in C and all simulators

$(FC): tools/match/fastcolossus.c tools/sim/cpu6502.c
	@mkdir -p build
	$(CC) -O2 -I tools/sim $^ -o $@

# Colossus with a keyboard, for the matches in which it thinks on our time.
build/keycolossus: tools/match/keycolossus.c tools/match/fastcolossus.c tools/sim/cpu6502.c
	@mkdir -p build
	$(CC) -O2 -I tools/sim $< tools/sim/cpu6502.c -o $@

# The Final ChessCard; its ROM is looked for in CHESSCARD_ROMS, see tools/match/chesscard.py.
build/chesscard: tools/match/chesscard.c tools/match/g65sc02.h
	@mkdir -p build
	$(CC) -O2 -std=c99 -Wall -Wextra $< -o $@

# The Mephisto MM V; its ROM is looked for in MM5_ROM.
build/mm5: tools/match/mm5.c tools/match/g65sc02.h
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

$(B)/test_%: tests/test_%.c tests/oracle.h $(MODEL_DEPS)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(INCLUDES) $< $(MODEL) -o $@

$(B)/san_test_%: tests/test_%.c tests/oracle.h $(MODEL_DEPS)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(SANITIZE) $(INCLUDES) $< $(MODEL) -o $@

$(B)/test_search-%: tests/test_search.c tests/oracle.h $(MODEL_DEPS)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(SIZE_$*) $(INCLUDES) $< $(MODEL) -o $@

$(B)/san_test_search-%: tests/test_search.c tests/oracle.h $(MODEL_DEPS)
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

.PHONY: test test-fast test-san test-vice c-test has-python
has-python:
	@$(PY) -c 'import chess, numpy, pytest' || \
	    { echo "$(PY) does not run, or lacks one of chess, numpy and pytest: PY= is a Python 3 that has them" >&2; exit 1; }

# The engine with the evaluation of Classic has these tests of the network's, too.
CORE_CLASSIC = EVAL=classic $(PYTEST) $(patsubst %,tests/test_%.py,shadow core embed game game_ponder place tournament)
test: has-python all c-test c-test-classic     ## every test; those of programs that are not here are skipped
	$(PYTEST) tests
	$(CORE_CLASSIC)

# These took 385 of 426 seconds.
SLOW := core shadow match colossus quirkafleeg leo chessxl
test-fast: has-python all c-test c-test-classic        ## without the longest: engine against model, matches, real opponents
	$(PYTEST) tests $(SLOW:%=--ignore=tests/test_%.py)

# Whole searches of the 6502 core, through its jump table, and of the model: 1,200 positions twice, the second
# time with a callback, then once each with tables of 0 and 2 KB; what a node costs; what is reported after each
# iteration; and texts for set_fen.
# With 8 processes, or WORKERS of them: about 3 min 25 s with 18 on a Ryzen 3900X.
# core-speed: how many nodes it reaches in the time of a move.
.PHONY: test-exact test-place core-speed
test-exact: has-python all      ## thousands of whole searches, engine and model side by side; minutes
	$(PY) tests/exact.py
# 2,922 links and as many runs of the routine in the simulator, WORKERS of them at once: 1 min 15 s with 20.
test-place: has-python image    ## the engine placed at every address there is, against the linker; minutes
	$(PY) tests/places.py
core-speed: has-python all      ## how many positions the engine searches in the time of a move
	$(PY) tests/exact.py measure

# How much of the engine, the model and the tools the tests run: docs/TESTING.md. In a copy of the tree, for there all is
# built to count, and nothing of the usual build is touched. EXACT=1 counts test-exact as well. The floor and the reasons for
# what never runs are in tests/coverage.json.
COVERAGE := build/coverage
COVERED := src model tests tools examples platforms docs Makefile VERSION LICENSE CHANGELOG.md README.md .gitignore .woodpecker.yml cog.toml
.PHONY: coverage
# Not with Classic's engine, which is not counted: core-test-classic is a step of its own in the pipeline.
coverage: has-python            ## how much of the engine, the model and the tools the tests run; as long as `test` and more
	@$(PY) -c 'import coverage' && test -x "$(MOS)/llvm-dwarfdump" || { echo "needs coverage in $(PY), and llvm-dwarfdump in MOS=" >&2; exit 1; }
	rm -rf $(COVERAGE)
	mkdir -p $(COVERAGE)/tree $(COVERAGE)/6502 $(COVERAGE)/exact $(COVERAGE)/marked
	cp -R $(COVERED) $(COVERAGE)/tree
	printf '[run]\nsource = %s\ndata_file = %s\nparallel = true\npatch = subprocess\n' \
	    "$(CURDIR)/$(COVERAGE)/tree/tools" "$(CURDIR)/$(COVERAGE)/python.data" > $(COVERAGE)/coveragerc
	CFLAGS='-O2 -DCOVERAGE --coverage' $(MAKE) -C $(COVERAGE)/tree all c-test
	COVERAGE_6502="$(CURDIR)/$(COVERAGE)/6502" $(MAKE) -C $(COVERAGE)/tree test CORE_CLASSIC=@: \
	    PYTEST='$(PY) -m coverage run --rcfile="$(CURDIR)/$(COVERAGE)/coveragerc" $(wordlist 2,99,$(PYTEST))'
	$(if $(EXACT),COVERAGE_6502="$(CURDIR)/$(COVERAGE)/exact" $(MAKE) -C $(COVERAGE)/tree test-exact)
	cp -R src/* $(COVERAGE)/marked
	$(PY) tools/coverage_report.py --mark $(COVERAGE)/marked
	set -e; for book in 0 1; do for table in 4 2 0; do $(MAKE) -C $(COVERAGE)/tree image relocatable ASM=../marked \
	    IMAGE=../images/book$$book-tt$$table BOOK=$$book TT_KB=$$table TT=0xC000; done; done
	cd $(COVERAGE)/tree && $(PY) -m coverage combine -q --rcfile=../coveragerc && \
	    $(PY) -m coverage json -q --rcfile=../coveragerc -o ../python.json
	$(PY) tools/coverage_report.py $(COVERAGE) --mos "$(MOS)" --cc "$(CC)" --floor tests/coverage.json

test-vice: has-python hosts     ## the example hosts, the placed engine and the simulator beside VICE, which needs the ROMs of the C64
	$(call NEED,$(X64SC),VICE)
	NM=$(MOS)/llvm-nm $(PY) tests/vice_check.py
	$(PY) tests/vice_place.py
	$(PY) tests/vice_opcodes.py

c-test: $(C_TESTS) $(C_TESTS:$(B)/%=run-%) size-limits

.PHONY: core-test-classic
core-test-classic: has-python
	$(CORE_CLASSIC)

.PHONY: c-test-classic
c-test-classic: build/hash_keys.h       # made first, or both would make it
	@$(MAKE) --no-print-directory EVAL=classic c-test

test-san: $(C_TESTS:$(B)/%=run-san_%)   ## the tests in C with the sanitizers of the compiler

run-%: $(B)/%
	@$<

# With sim6502 of SIM6502= (a command, with its arguments if it needs some) or the PATH, else in docker. It has no limit of
# time: a core that does not come back runs on.
SIM6502 ?= $(shell command -v sim6502 2>/dev/null)
SIM6502_IMAGE := ghcr.io/barryw/sim6502:v5.0.1@sha256:08a9a9a97261aff4a75bf3bea719506a8b37887a891ce7fe2e97070b3fef9ea9
IN_DOCKER = docker run --rm -v "$(CURDIR)/build/sim6502:/suites:ro" $(SIM6502_IMAGE) -s /suites/$*/caissa.6502
.PHONY: sim6502-suites test-sim6502
sim6502-suites: $(SUITES)       ## what test-sim6502 runs, in build/sim6502
test-sim6502: $(SUITE_PLACES:%=run-suite-%)     ## what a host sees, run by sim6502, the engine at three places in memory
$(SUITE_PLACES:%=run-suite-%): run-suite-%: sim6502-suites
	@test -n '$(SIM6502)' || command -v docker >/dev/null || { echo "sim6502 is missing: SIM6502= is its command, or have" \
	    "it in the PATH, from https://github.com/barryw/sim6502/releases; or docker, which gets its image" >&2; exit 1; }
	$(if $(SIM6502),$(SIM6502) -s build/sim6502/$*/caissa.6502,$(IN_DOCKER))

.PHONY: lint match
lint:           ## is every tracked file in its place, and none of them an output?
	@MAKE=$(MAKE) tools/lint.sh

HOW_TO_MATCH := ARGS="asm:build/6502/core:14000000 colossus --openings tools/match/openings/openings_colossus.txt --count 4 --out build/NAME"
match: has-python all   ## a match, ARGS="SIDE SIDE --openings FILE --count N --out DIR"; sides: tools/match/engines.py
	@test -n '$(ARGS)' || { echo 'make match $(HOW_TO_MATCH)' >&2; exit 1; }
	$(PY) tools/match/run_match.py $(ARGS)

# By name, never a pattern, and no directory but the caches of Python, the links of caissa.rel and the engine with the book of a release: matches, training data and images made with IMAGE= are in build/ too.
.PHONY: clean
clean:          ## removes what the build made, by name: matches and data in build/ stay
	rm -rf build/pycache build/pytest $(COVERAGE) "$(IMAGE)/links" "$(RELEASE)/book"
	rm -f $(addprefix build/plus4/,smoke.prg chess.prg chess.labels caissa.d64) $(RELEASE)/caissa-$(VERSION).tar.gz $(RELEASE)/caissa-$(VERSION).zip
	rm -f $(FC) build/gen_hash build/hash_keys.h build/keycolossus build/chesscard build/mm5 build/curve.dylib
	rm -f $(KERNELS) $(foreach n,32 64,$(addprefix $(KERNEL)/,kernel-$(n).elf kernel-$(n).sym $(n)/tables.inc $(n)/kernel.o))
	rm -f $(foreach e,$(EVALS),build/$(e)/model $(C_TESTS:$(B)/%=build/$(e)/%) $(C_TESTS:$(B)/%=build/$(e)/san_%))
	rm -f $(SUITES) $(foreach place,$(SUITE_PLACES),$(addprefix build/sim6502/$(place)/,host.o host.elf)) build/sim6502/caissa.i
	rm -f $(foreach model,pal ntsc,$(PICTURES:%=build/chess/%-$(model).png))
	rm -f $(patsubst $(IMAGE)/%,$(TOURNAMENT)/%,$(CORE_OBJECTS)) $(addprefix $(TOURNAMENT)/,variables gen_tables tables.s constants.inc core.elf \
	    core.bin core.sym places.h fits.ld alone.prg alone.prg.elf caissa.prg caissa.d64)
	rm -f $(CORE_OBJECTS) $(SHADOWS) $(CORE_SIMS) $(SIMS)/search_for_shadow.c $(addprefix $(IMAGE)/,variables \
	    gen_tables tables.s constants.inc core.elf core.bin core.sym core.prg caissa.rel place.o place.bin fits.ld example.prg example.prg.elf \
	    fits-chess.ld chess-alone.prg chess-alone.prg.elf chess.prg \
	    basic.prg hosts.d64 caissa.a caissa.asm caissa.inc)
	$(if $(filter 0,$(CLASSIC)),@$(MAKE) --no-print-directory EVAL=classic clean)
