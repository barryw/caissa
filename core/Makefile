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
INCLUDES := -Imodel -Ibuild -DEVAL_HEADER='"eval_$(EVAL).h"'
MODEL := model/position.c model/moves.c model/search.c model/eval_$(EVAL).c
MODEL_DEPS := $(MODEL) model/position.h model/moves.h model/search.h model/eval.h model/eval_$(EVAL).h \
              build/hash_keys.h
C_TESTS := $(B)/test_position $(B)/test_moves $(B)/test_eval \
           $(B)/test_search

.PHONY: build test test-san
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

test: build
	@for t in $(C_TESTS); do $$t || exit 1; done
	$(PY) -m pytest test -q

test-san: $(C_TESTS:$(B)/%=$(B)/san_%)
	@for t in $^; do $$t || exit 1; done
