# Caïssa

Caïssa is a chess engine for the Commodore 64, written in 6502 assembly.

```sh
make            # lists what there is to make
make image      # the engine, build/6502/core.bin
make -j4 test   # every test
make clean      # removes what the build made
```

The build needs a C compiler and [llvm-mos](https://github.com/llvm-mos/llvm-mos) (`MOS=` is its bin directory), the tests also Python 3 with python-chess, numpy and pytest. The `Makefile` says what else the matches need.

- [docs/EMBEDDING.md](docs/EMBEDDING.md): how to use the engine in a program of your own
- [docs/TESTING.md](docs/TESTING.md): the kinds of tests, how to run them, and how much of the engine they run
- [docs/RESULTS.md](docs/RESULTS.md): how strong it is, and how that was measured

`src` is the engine, and `model` its reference in C, which the tests compare it with move by move.

History: until commit e9ced46 this repository held an older engine, written in C.
