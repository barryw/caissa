<p align="center">
  <img src="docs/header.svg" width="1056" alt="Caïssa, a chess engine for the C64: the name in striped pixel letters, beside it a white knight, a white queen and a red king">
</p>

<p align="center">
  <a href="CHANGELOG.md"><img src="docs/badge-version.svg" alt="version 1.1.0"></a>
  <a href="LICENSE"><img src="docs/badge-license.svg" alt="license BSD 2-Clause"></a>
  <a href="docs/TESTING.md#coverage"><img src="docs/badge-coverage.svg" alt="engine coverage 99.7%"></a>
  <a href="#in-memory"><img src="docs/badge-size.svg" alt="engine 24 KB of 6502 code and data"></a>
  <a href="https://madespec.org/"><img src="docs/badge-made.svg" alt="MADE I3 / E4"></a>
</p>

# Caïssa

**A chess engine for the Commodore 64, written in 6502 assembly.** It needs no cartridge and no more memory than a stock C64 has. Play against it, or put it into a program of your own. AI wrote the code, under human direction: [how it was built](#how-it-was-built).

<p align="center">
  <img src="docs/chess.png" width="384" alt="The game on the C64: the board on the left, players, level and best move on the right, and a hint for White, G1E2">
</p>

- **It plays by all the rules**: castling, en passant, every promotion, and draws by repetition, by fifty moves and by too few pieces.
- **It is small**: 24 KB of code and data, 4 KB of working memory, and a table of 4 KB, 2 KB or none.
- **It is easy to plug in**: your program gives commands such as play, hint, take back and move now, and is told of all that happens.
- **It is only about chess**: it draws nothing, reads no keys and leaves the KERNAL alone. Screen, sound and clocks are yours.
- **It is tested**: the tests run 99.7% of its instructions, and compare it with a model in C, search by search.

## How strong it is

Caïssa played long matches against other chess programs for the C64. The score counts a win as one point and a draw as half. Below it is the 95% interval: the smaller the match, the wider it is.

<p align="center">
  <img src="docs/strength.svg" width="720" alt="Bar chart of Caïssa's score in the thirteen matches of the table below: every bar is over the line of an even match, the longest against Caissa 5.2, the shortest against The Final ChessCard with its time credit">
</p>

| Opponent | Caïssa's score | Time a move | Games |
|---|---|---|---|
| The Final ChessCard, level 15, with its time credit | **61.1%**<br>56.5–65.8% | card 24.7 s, Caïssa 13.8 s | 400 |
| The Final ChessCard, level 15 | **73.1%**<br>69.0–77.3% | equal, 13.3 million cycles | 400 |
| The Final ChessCard, level 244 | **86.75%**<br>82.6–90.9% | equal, about 170 s | 200 |
| Quirkafleeg C64 1.4.0 | **62.4%**<br>57.9–66.9% | 15 s | 400 |
| Quirkafleeg, tournament level | **67.5%**<br>61.3–73.7% | 40 moves in 2 hours, then 20 an hour | 200 |
| LEO VIII.1 | **67.9%**<br>63.6–72.2% | 15 s | 400 |
| LEO VIII.1, tournament level | **71.5%**<br>65.6–77.4% | 40 moves in 2 hours, then 20 an hour | 200 |
| Chess XL 1.1.2 | **75.1%**<br>71.3–78.9% | about 17 s | 400 |
| Chess XL 1.1.2, level of 3 minutes | **74.25%**<br>69.3–79.2% | about 2.5 minutes | 200 |
| Chess XL 1.1.2 with a 16 MB REU, Caïssa without | **76.6%**<br>73.1–80.2% | about 17 s | 400 |
| Colossus Chess 4.0, default level | **95.25%**<br>93.4–97.1% | 14 million cycles | 400 |
| Colossus Chess 4.0, at its strongest | **97.25%**<br>95.1–99.4% | 180 s | 200 |
| Caissa 5.2 by Friedhelm Wrensch | **98.0%**<br>96.5–99.5% | 30 s | 200 |

**The rating is between about 2160 and 2300 at 3 minutes a move**: around 2200, give or take 100, on the scale of Stockfish's levels. At 14 seconds a move it is between about 1780 and 1890. **This is not a FIDE rating.** Caïssa has played programs, not rated people.

Please read the scores with this beside them:

- **Nothing was played on a real C64.** The programs ran in simulators that count cycles and in the emulator [VICE](https://vice-emu.sourceforge.io). Seconds are for Caïssa with the screen off; with it on it needs 7 to 9% more. LEO cannot switch its screen off, which takes about 5.5% of its cycles, and they count. Caissa 5.2 played with its screen on, too.
- **The hardware is not always the same.** The Final ChessCard has a 65SC02 of its own, at about five times the C64's clock rate. Its time credit gives it more time still, and with it the match is at its closest. The two equal matches are without that credit. With it, as the card is sold, the C64 would have asked the card for about 642 s a move at level 244, so 86.75% is no result against that level as sold. And the times are equal with Caïssa's screen off; with it on, Caïssa would need as much as the card or more.
- **The clock was kept outside the engine.** The match program spent Caïssa's time unevenly, more on hard moves. The engine does not do that by itself, and the game below does not do it either.
- **Caïssa had no opening book and did not think on the opponent's time.** Nor did the opponents, but for Colossus at its strongest, which did both. All the opponents can, but we switched it off, so these are not always the settings they start with. Of Caissa 5.2 we have seen no book. Only Chess XL's book cannot be switched off, but the openings leave it.
- **The games against Colossus and Caissa 5.2 were not all played out.** There a side that was ahead by a rook for ten half-moves won.

[docs/RESULTS.md](docs/RESULTS.md) has every match with its conditions, and one more against Quirkafleeg, in which Caïssa had no clock.

## How it was built

**AI wrote all of the code in this repository, and I directed the work.** The code is by Anthropic's Claude: nearly all of it by Opus 5.6, with a few commits by Sonnet 5.6. That goes for the 6502 assembly, the C model, the tools and the tests. I take no credit for writing any of it.

AI disclosure ([MADE](https://madespec.org/)): `MADE: I3 / E4 (Ideation: Directed; Execution: Autonomous) [Claude Code]`

The project is mine. I decided what to build, how good it had to be, which engines it had to beat and when it was done. I'd challenge anybody to tell me I have no right to call it mine.

I'd also challenge anybody to call it slop. The source is here, the tests run nearly every instruction of the engine, and the [results](docs/RESULTS.md) say under which conditions each match was played, also where they don't flatter it. Read it, run it, play it.

I have mad respect for the developers who still write code for these old machines by hand. Quirkafleeg, whose author also had help from Claude, gave Caïssa one of its hardest fights. I'm absolutely proud to have a 6502 chess engine this strong in 2026.

If you find a position that trips Caïssa up, I'd love to see it.

*Barry Walker*

## Play it

The archive of a [release](https://github.com/barryw/caissa/releases) has everything built, or make it yourself with `make release`. `caissa.d64` is a disk for the C64: type `LOAD"CHESS",8`, and then `RUN`. `caissa-plus4.d64` is one for a Plus/4 with 64 KB, with the same engine and a plainer game: type the same. Both were tried in the emulator VICE, not yet on a real C64 or Plus/4.

To start the game in [VICE](https://vice-emu.sourceforge.io), in the directory of the archive:

<!-- archive x64sc -->
```sh
x64sc -autostartprgmode 1 -autostart build/6502/chess.prg
```

Type a move as `E2E4` and press RETURN; `E7E8Q` also says what the pawn becomes. While the computer thinks, SPACE makes it move at once. The function keys do what the screen says: hint, take back, resign, new game, the level, and who plays each side, you or the computer. It is a plain game, there to try the engine.

## Use it in your program

This is the heart of a program that makes the engine play a move, for the assembler ACME:

<!-- examples/first.a -->
```asm
start:  jsr caissa_new_game             ; the usual position, White to move
        lda #3
        sta caissa_depth                ; how far to think: 3 half-moves
        jsr caissa_go                   ; the engine thinks for White, and plays
        bne wrong                       ; A = 0: done
        jsr caissa_write_text           ; the move as e2e4, in ASCII, with a 0 at the end
```

The whole program is `examples/first.a`. There is one like it for KickAssembler, ca65 and C. In the archive of a release this makes and starts it:

<!-- archive acme x64sc -->
```sh
acme -I build/6502 -f cbm -o first.prg examples/first.a
x64sc -autostartprgmode 1 -autostart first.prg
```

**Start with [docs/GETTING-STARTED.md](docs/GETTING-STARTED.md).** It goes from the archive to the first move.

## Build it from source

You need git, make, a C compiler, Python 3 and the [llvm-mos SDK](https://github.com/llvm-mos/llvm-mos-sdk), which has the assembler. VICE is for playing, ACME and cc65 are for the tests of the examples.

| System | What to install |
|---|---|
| macOS, with [Homebrew](https://brew.sh) | `xcode-select --install` and `brew install vice acme cc65` |
| Debian and Ubuntu | `sudo apt install build-essential git curl python3-venv acme cc65`. VICE is in Debian's `contrib` and Ubuntu's `multiverse`, without the ROMs of the C64, which it needs |

Then, on macOS; on Linux put `linux` for `macos`:

<!-- setup -->
```sh
git clone https://github.com/barryw/caissa.git
cd caissa
mkdir -p build
curl -Lo build/llvm-mos.tar.xz \
  https://github.com/llvm-mos/llvm-mos-sdk/releases/download/v23.5.0/llvm-mos-macos.tar.xz
tar -xf build/llvm-mos.tar.xz -C build
export MOS="$PWD/build/llvm-mos/bin"
python3 -m venv .venv
. .venv/bin/activate
pip install chess numpy pytest
```

<!-- repository mos-c64-clang -->
```sh
make image          # the engine, build/6502/core.bin
make game           # the game with the engine in it, build/6502/chess.prg
make version        # version, commit and SHA-256 of the engine
```

| Command | What it does |
|---|---|
| `make run` | plays the game in VICE |
| `make -j4 test` | every test. Those of programs that you do not have are skipped |
| `make -j4 test-fast` | the same without the longest |
| `make release` | the archives of a release |
| `make` | lists all there is to make |

The engine of version 1.1.0 comes out the same byte for byte. Its SHA-256 is `81ad65fc22f06a028b24bb48904ea0f067ceeec744d5950f29535bee2865d385`.

## In memory

| Address | Bytes | What it holds |
|---|---|---|
| `$0002`-`$005A` | 89 | zero page, only while a call runs; then your bytes are back |
| `$2000`-`$7FFF` | 24,576 | the engine |
| `$8000`-`$8FFF` | 4,096 | its working memory |
| `$9000`-`$9FFF` | 4,096 | table of positions already searched; 2 KB or none is possible |

That leaves `$0801` to `$1FFF` and `$C000` to `$CFFF` to your program, with the KERNAL and BASIC where they are. These are the usual addresses. The engine can lie [elsewhere](docs/INTEGRATION.md#at-other-addresses): `place.py` moves it on your computer, `place.bin` in the C64. It needs RAM, and an NMOS 6502, 6510 or 8500, for it uses undocumented opcodes.

## How it works

- **Evaluation**: a small neural network with 768 inputs and 8 hidden units for each side, trained on games of the engine against itself. Each move changes only the sums that it touches.
- **Search**: iterative deepening and alpha-beta, with a hash table, null move, killers and history, late move reductions, and a search of captures at the end of each line.
- **Speed**: in the matches against Quirkafleeg it searched 3,678 positions a move at 15 seconds, 4.78 half-moves deep in the mean, and 48,705 at about 3 minutes, 7.43 deep.
- **Opening book**: 409 positions in 2 KB, if you want it. In a test of 32,000 games it showed neither a gain nor a loss.
- **Interface**: 18 commands and one hook that hears of 11 kinds of events. Nine more calls are for a program that wants to do the rest itself.

## How it is tested

The engine exists twice: in assembly, and as a [model in C](https://github.com/barryw/caissa/tree/main/model). A simulator runs the 6502 code cycle by cycle beside the model, and any difference in move, score, positions or depth is a failure. python-chess is the referee for the rules.

The build fails if the tests run less than 99.7% of the engine's instructions, or take less than 96.3% of the ways of its branches. Each instruction that never runs has its reason [written down](https://github.com/barryw/caissa/blob/main/tests/coverage.json). [docs/TESTING.md](docs/TESTING.md) says more.

## Documents

| Document | What is in it |
|---|---|
| [GETTING-STARTED.md](docs/GETTING-STARTED.md) | the engine in a program of your own, up to its first move |
| [INTEGRATION.md](docs/INTEGRATION.md) | a whole game, step by step |
| [API.md](docs/API.md) | every call, field and event |
| [TROUBLESHOOTING.md](docs/TROUBLESHOOTING.md) | what goes wrong, by what you see |
| [TESTING.md](docs/TESTING.md) | the tests, and how much of the engine they run |
| [RESULTS.md](docs/RESULTS.md) | every match and measurement |
| [CHANGELOG.md](CHANGELOG.md) | what is new in each version |

## The repository

| Directory | What is in it |
|---|---|
| [`src`](https://github.com/barryw/caissa/tree/main/src) | the engine |
| [`model`](https://github.com/barryw/caissa/tree/main/model) | its model in C |
| [`examples`](https://github.com/barryw/caissa/tree/main/examples) | the game, and small programs that use the engine |
| [`tests`](https://github.com/barryw/caissa/tree/main/tests) | the tests |
| [`tools`](https://github.com/barryw/caissa/tree/main/tools) | simulators, matches, training, release |
| [`docs`](https://github.com/barryw/caissa/tree/main/docs) | the documents |

## Contributing

Bug reports and changes are welcome, in the [issues](https://github.com/barryw/caissa/issues) and as pull requests. A game that went wrong is best sent as its position or its moves, with the output of `make version`.

- **The engine is only about chess.** Screen, keys, sound, clocks and network belong to the program that uses it.
- A change of the engine is made in `src` and in `model`, and `make test` and `make lint` have to pass.
- A claim about strength needs a match, with its rules written down first and its interval beside the score.

## License and thanks

Caïssa is under the [BSD 2-Clause license](LICENSE). `chess.prg` also has runtime code of the llvm-mos SDK in it, under Apache 2.0 with LLVM Exceptions.

Thanks to the people behind [llvm-mos](https://github.com/llvm-mos/llvm-mos), [VICE](https://vice-emu.sourceforge.io), [python-chess](https://github.com/niklasf/python-chess), [sim6502](https://github.com/barryw/sim6502) and [Stockfish](https://stockfishchess.org). And to the authors of Colossus Chess, The Final ChessCard, Quirkafleeg, LEO and Chess XL: a chess engine needs good opponents, and these are.

Caïssa is the goddess of chess, and others have named programs after her. One of them is for the C64 too: [Caissa 5.2](https://archive.org/details/Caissa_1986_Dynamics_de) by Friedhelm Wrensch, from the eighties. This one shares the name with it, and nothing else.
