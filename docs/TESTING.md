# Tests

| Command | What runs | Time |
|---|---|---|
| `make -j4 test` | everything in `tests/` that pytest finds, and the tests in C | 7 minutes |
| `make -j4 test-fast` | the same without the longest | 2 minutes |
| `make test-sim6502` | the interface as a host sees it, by [sim6502](https://github.com/barryw/sim6502) | seconds |
| `make coverage` | the tests again, counted | 7 minutes |
| `make test-exact` | 1,200 positions searched by engine and model, four times | 3 to 4 minutes on 18 cores |
| `make test-place` | the engine placed at every address there is | 1 to 2 minutes on 20 cores |
| `make test-game` | the chess game in VICE, PAL and NTSC, played by its keys and its screen | 10 minutes; needs VICE, the ROMs of the C64 and the SDK of llvm-mos |
| `make test-vice` | the example hosts and the simulator beside VICE | needs VICE and the ROMs of the C64 |
| `make test-plus4` | the same image on a Plus/4 in VICE, PAL and NTSC, beside the simulator, and the game of `make game-plus4`, played by its keys | 3 minutes; needs VICE, the ROMs of the Plus/4 and ACME |
| `make test-san` | the tests in C with the sanitizers of the compiler | 1 minute |

`make` alone lists all targets. What needs a program that you do not have, such as another chess program for a match, is skipped and says so (`python3 -m pytest -rs tests`). The pipeline in `.woodpecker.yml` runs the sim6502 suites, `test-fast`, `coverage`, which has all of `test` in it, and `lint` on every pull request. A tag such as `v1.0.0` runs the same, and then publishes the archives of `make release` as a release on GitHub.

## What each kind proves

**The model.** `model/` is the engine in C. `tests/test_*.c` test it by itself: moves by perft, positions made and unmade, the search against a plain minimax, the evaluation by what must hold for it, such as that both colours are treated alike.

**Classic.** `EVAL=classic` builds the model and the engine with the evaluation that has no network: `make EVAL=classic image build/classic/model`, in `build/classic/6502` and `build/classic`. `test` and `test-fast` run the tests in C for both evaluations. The tests of the engine take `EVAL` from the environment, and `test` runs those of the routines, whole searches, the interface and the placers for Classic, too; `make core-test-classic` runs these alone. `tests/test_classic.py` looks for the network in that image and its map. `coverage` does not count `src/eval_classic.s`. For Classic, `tests/test_eval.c` works the score out a second time, straight from the board. `make EVAL=classic kernels` builds its evaluation for the 6502 and the program that times it, `build/classic/timing-32`, which stops at the first score that is not the model's. `tests/test_classic.py` runs it and shows that a wrong kernel is noticed.

**Perft of the assembly.** `test_perft_of_the_assembly` in `tests/test_shadow.py` lets the 6502 code itself count the moves in six known positions, 4 or 5 half-moves deep, 15 million positions in all. Its own routines generate each move, test whether it is legal, play it and take it back, on the memory of the C64; no move comes from the model. The numbers are those of python-chess.

**Engine against model.** The simulator in `tools/sim/` runs the 6502 code cycle by cycle, with the model beside it. `shadow` compares every single routine at each call (`tests/test_shadow.py`), `core_sim` whole searches: move, score, nodes, depth and all that is left in memory (`tests/test_core.py`, `tests/exact.py`). Both also stop at a write outside the engine's memory, `core_sim` at a read of the ROMs, too. To show that they can fail, some tests put a fault into the engine and expect that it is found.

**The interface.** `tests/test_game.py` and `tests/test_embed.py` play thousands of moves and commands with python-chess as the referee.

**The chess game.** `tests/test_chess.py` plays `examples/chess` as a person does: it types keys and reads the screen, and python-chess says after every move what has to be there. It runs in the simulator, with a clock and GETIN for a KERNAL, and is skipped without the SDK of llvm-mos; `tests/vice_chess.py` runs the same tests in VICE.

**The tournament program.** `tests/test_tournament.py` plays `examples/tournament` in the same simulator. Every move and every main line on the screen has to be legal, it has to say truly whether it expected a move, and the clocks have to go on over midnight and over the time control.

**The Mephisto MM V.** `tests/test_mm5.py` plays the chess computer in the simulator of `tools/match/mm5.c` and replays a game whose display was recorded in MAME; `MM5_ALL=1` replays all ten and one in which the MM V shows an error of its own. It needs the ROM, in the directory `MM5_ROM`, and what needs it is skipped without.

**The release.** `tests/test_release.py` makes the archive in two directories, which must give the same bytes, and lets a small program play that is made from the unpacked archive alone.

**The simulator.** `tests/test_nmos6502.py` tests the instructions and their cycles, `tests/vice_opcodes.py` compares them with VICE.

**The documents.** `tests/test_docs.py` looks whether each block of code in the four documents for a developer stands, as it is, in the program that the line above it names, and runs those programs of `examples/`. It gives the commands of the documents in an unpacked archive. To change a block, change the program and copy the lines. The fifth is README.md: its scores, its other numbers and the conditions beside them are compared with the files that they come from.

**Matches.** `tests/test_match.py` and the tests of the opponents are about the tools that play the matches of [RESULTS.md](RESULTS.md), not about strength.

## The sim6502 suites

`tests/sim6502/caissa.6502` has one short case for each promise of [API.md](API.md) that sim6502 can show: every command, status and event, castling, en passant and promotion there and back, each end of a game, saving, `reset`, and the bare core. It reads as an example of how to use the engine. `tests/sim6502/host.s` is the host: a routine for each command, and a hook that notes the events.

`make test-sim6502` runs the file with the engine at three places, put there by `tools/place.py`:

| | Engine | Working memory | Table | Zero page |
|---|---|---|---|---|
| `usual` | `$2000` | `$8000` | `$9000` | `$02` |
| `low` | `$1000` | `$7000` | `$8000` | `$02` |
| `apart` | `$3000` | `$C000` | `$1000` | `$78` |

It takes sim6502 from `SIM6502=` or the `PATH`, else its docker image. sim6502 does not end a routine that never returns: if a run stands still, that is a failure, and the last line names the case before it.

sim6502 has no interrupts, so these stay with our own simulator, in `tests/test_game.py` and `tests/test_core.py`:

- MOVE NOW, CANCEL and `stop` from an interrupt, at any cycle of a search, and how long the engine then still takes
- a report that an interrupt reads while it is written
- the most cycles between two ticks, and the interrupt flag
- writes outside the engine's memory, and reads of the ROMs
- the opening book, and tables of 0 and 2 KB

## Coverage

`make coverage` copies the sources to `build/coverage/tree`, builds the programs there so that they count, and runs `make test`, without the engine with Classic, which it does not count (`make core-test-classic`). A test that fails ends it. It needs [coverage](https://coverage.readthedocs.io) for Python, `llvm-dwarfdump` beside the assembler in `MOS=`, and a C compiler that can link with `--coverage` and has gcov; a clang without its profile runtime cannot (`CC=gcc`). The results are in `build/coverage`: `summary.txt` and `summary.json` the table, `never.txt` every instruction that did not run and every other branch that went only one way, with source line. `make coverage EXACT=1` adds a second table with `test-exact`.

**The engine.** The simulator notes for each address whether an instruction began there, and for each branch whether it was taken and whether not. What is an instruction comes from the assembler, which with `-g` writes down the source line of each; data has none. An instruction whose operand is changed while it runs is an instruction like any other. One in a macro counts at each place where the macro is used. The engine is built with and without book and with three sizes of table; what the builds have in common counts once. A branch with the comment `always` has one way, and it is an error if it goes the other; in a macro it counts with two, and the table says how many of the missing ways are of such branches. A run counts only if it loaded the engine byte for byte, wherever `tools/place.py` can put it: not with a fault that a test has put there. The sim6502 suites do not count.

**The model and the tools** are counted by line, with gcov and coverage.py. Tools that play against other programs are only partly run where these are missing.

**The floor.** `tests/coverage.json` has the lowest figures for the engine that are accepted, and a reason for each instruction that does not run and each branch that goes only one way. `make coverage` fails if

- a figure is below the floor,
- an instruction does not run, or a branch goes only one way, and has no reason there, or
- a reason there is for one that does run, or goes both ways.

The simulator of all other targets is compiled without any of this, so it is not slowed.

## A release

The version comes from the titles of the pull requests since the last tag, by [Conventional Commits](https://www.conventionalcommits.org); the pipeline refuses another title. `fix:` and `perf:` make a patch, `feat:` a minor version, and `!` before the colon, or `BREAKING CHANGE:` in the text, a major one. `docs:`, `test:`, `ci:`, `build:`, `chore:`, `refactor:` and `style:` make none.

```sh
cog bump --auto --dry-run
make bump
git push --follow-tags
```

`make bump` needs [cog](https://docs.cocogitto.io) and runs on main only. `tools/set_version.py` writes the version, which is in the engine too, and the new hash of the engine; then the tests of the documents and the release run, and cog writes CHANGELOG.md, commits and tags. The tag makes the pipeline publish.
