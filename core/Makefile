# Lean C64 core.
PY ?= python3
FC := ../tools/fastcolossus/fastcolossus

.PHONY: build test
build: $(FC)

$(FC): ../tools/fastcolossus/fastcolossus.c ../tools/fast6502_bridge/cpu6502.c
	$(CC) -O2 -I ../tools/fast6502_bridge $^ -o $@

test: build
	$(PY) -m pytest test -q
