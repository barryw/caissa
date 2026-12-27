# Caïssa

Caïssa is a chess engine for the Commodore 64, written in 6502 assembly.

```sh
make            # lists what there is to make
make image      # the engine, build/6502/core.bin
make run        # a game of chess against it, in VICE
make -j4 test   # every test
make clean      # removes what the build made
```

![The game after some moves, with a hint](docs/chess.png)

The game is plain, and there to try the engine: `examples/chess`, one file in C. `make game` makes `build/6502/chess.prg`, one file to LOAD and RUN on a C64; it was tried in VICE, not yet on a real one. Type a move as `E2E4` and press RETURN; `E7E8Q` also says what the pawn becomes. While the computer thinks, SPACE makes it move at once. The function keys do what the screen says beside them: each side is a human or the computer, and that may change in the middle of a game.

The build needs a C compiler and [llvm-mos](https://github.com/llvm-mos/llvm-mos) (`MOS=` is its bin directory), the game [the llvm-mos SDK](https://github.com/llvm-mos/llvm-mos-sdk) and VICE, the tests also Python 3 with python-chess, numpy and pytest. The `Makefile` says what else the matches need.

- [docs/GETTING-STARTED.md](docs/GETTING-STARTED.md): the engine in a program of your own, up to its first move
- [docs/INTEGRATION.md](docs/INTEGRATION.md): a whole game, step by step
- [docs/API.md](docs/API.md): every call, field and event
- [docs/TROUBLESHOOTING.md](docs/TROUBLESHOOTING.md): what goes wrong, by what you see
- [docs/TESTING.md](docs/TESTING.md): the kinds of tests, how to run them, and how much of the engine they run
- [docs/RESULTS.md](docs/RESULTS.md): how strong it is, and how that was measured

`src` is the engine, and `model` its reference in C, which the tests compare it with move by move.

History: until commit e9ced46 this repository held an older engine, written in C.
