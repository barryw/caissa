# Caïssa

Caïssa is a chess engine for the Commodore 64, written in 6502 assembly.

```sh
make            # the image, core/build/6502/core.bin
make test       # every test
make clean      # removes what the build made
```

The build needs a C compiler and [llvm-mos](https://github.com/llvm-mos/llvm-mos) (`MOS=` is its bin directory), the tests also Python 3 with python-chess, numpy and pytest. `core/Makefile` says what else the matches need.

- [core/6502/EMBEDDING.md](core/6502/EMBEDDING.md): how to use the engine in a program of your own
- [core/RESULTS.md](core/RESULTS.md): how strong it is, and how that was measured

`core/6502` is the engine, and `core/model` its reference in C, which the tests compare it with move by move.

History: until commit e9ced46 this repository held an older engine, written in C.
