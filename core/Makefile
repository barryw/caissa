# Lean C64 core.
PY ?= python3
FC := ../tools/fastcolossus/fastcolossus
CFLAGS ?= -O2
CFLAGS += -std=c99 -Wall -Wextra
SANITIZE := -fsanitize=address,undefined -fno-sanitize-recover=all

MODEL := model/position.c model/moves.c
MODEL_DEPS := $(MODEL) model/position.h model/moves.h build/hash_keys.h
C_TESTS := build/test_position build/test_moves

.PHONY: build test test-san
build: $(FC) build/model $(C_TESTS)

$(FC): ../tools/fastcolossus/fastcolossus.c ../tools/fast6502_bridge/cpu6502.c
	$(CC) -O2 -I ../tools/fast6502_bridge $^ -o $@

build/gen_hash: model/gen_hash.c
	@mkdir -p build
	$(CC) $(CFLAGS) $< -o $@

build/hash_keys.h: build/gen_hash
	build/gen_hash > $@.tmp && mv $@.tmp $@

build/model: model/main.c $(MODEL_DEPS)
	$(CC) $(CFLAGS) -Imodel -Ibuild $< $(MODEL) -o $@

build/test_%: test/test_%.c test/oracle.h $(MODEL_DEPS)
	$(CC) $(CFLAGS) -Imodel -Ibuild $< $(MODEL) -o $@

build/san_test_%: test/test_%.c test/oracle.h $(MODEL_DEPS)
	$(CC) $(CFLAGS) $(SANITIZE) -Imodel -Ibuild $< $(MODEL) -o $@

test: build
	@for t in $(C_TESTS); do $$t || exit 1; done
	$(PY) -m pytest test -q

test-san: $(C_TESTS:build/%=build/san_%)
	@for t in $^; do $$t || exit 1; done
