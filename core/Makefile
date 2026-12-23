# Lean C64 core.
PY ?= python3
FC := ../tools/fastcolossus/fastcolossus
CFLAGS ?= -O2
EVAL ?= seed
CFLAGS += -std=c99 -Wall -Wextra
SANITIZE := -fsanitize=address,undefined -fno-sanitize-recover=all

# The default evaluation builds into build/, any other into build/EVAL/, so a
# binary made with one evaluation is never taken for another.
B := $(if $(filter seed,$(EVAL)),build,build/$(EVAL))
# net8 and net16 are one source with their own number of hidden units and weights.
HIDDEN := $(patsubst net%,%,$(filter net%,$(EVAL)))
SOURCE := model/eval_$(if $(HIDDEN),net,$(EVAL))
INCLUDES := -Imodel -Ibuild -DEVAL_HEADER='"$(notdir $(SOURCE)).h"' \
            $(if $(HIDDEN),-DNET_HIDDEN=$(HIDDEN) -DNET_WEIGHTS='"$(EVAL)_weights.h"')
MODEL := model/position.c model/moves.c model/search.c $(SOURCE).c
DATA := $(if $(filter-out seed,$(EVAL)),model/$(EVAL)_weights.h)
MODEL_DEPS := $(MODEL) $(DATA) model/position.h model/moves.h model/search.h model/eval.h $(SOURCE).h \
              build/hash_keys.h
C_TESTS := $(B)/test_position $(B)/test_moves $(B)/test_eval \
           $(B)/test_search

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

# test and test-san run every C test with the seed and test_eval with the others,
# whatever EVAL is, side by side. c-test runs every C test with EVAL.
OTHERS := hand net8 net16
SHARED := $(FC) build/hash_keys.h       # made first, or both would make them

.PHONY: build test test-san c-test c-test-san
build: $(FC) $(B)/model $(C_TESTS)

$(FC): ../tools/fastcolossus/fastcolossus.c ../tools/fast6502_bridge/cpu6502.c
	$(CC) -O2 -I ../tools/fast6502_bridge $^ -o $@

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

# test_search includes search.c itself.
$(B)/test_search $(B)/san_test_search: MODEL := $(filter-out model/search.c,$(MODEL))

test: $(SHARED)
	@$(MAKE) --no-print-directory -j4 c-test-of-seed $(OTHERS:%=eval-test-of-%)
	$(PY) -m pytest test -q

c-test-of-seed:
	@$(MAKE) --no-print-directory c-test EVAL=seed

c-test-san-of-seed:
	@$(MAKE) --no-print-directory c-test-san EVAL=seed

eval-test-of-%:
	@$(MAKE) --no-print-directory EVAL=$* build/$*/test_eval
	@build/$*/test_eval

eval-test-san-of-%:
	@$(MAKE) --no-print-directory EVAL=$* build/$*/san_test_eval
	@build/$*/san_test_eval

c-test: build
	@for t in $(C_TESTS); do $$t || exit 1; done

test-san: $(SHARED)
	@$(MAKE) --no-print-directory -j4 c-test-san-of-seed $(OTHERS:%=eval-test-san-of-%)

c-test-san: $(C_TESTS:$(B)/%=$(B)/san_%)
	@for t in $^; do $$t || exit 1; done
