# Changelog

The form is that of [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and the numbers follow
[Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [1.0.0] - 2026-12-27

A new engine, written by hand in 6502 assembly. It has nothing in common with the one that this repository held before,
which was written in C and ended at commit e9ced46.

### Added

- A chess engine for the Commodore 64 in 24 KB, with 4 KB of working memory and a table of 0, 2 or 4 KB. All rules are
  there: draws by repetition, by fifty moves and by too few pieces, too.
- An opening book of 2 KB, if you want it.
- One interface for a program with a board on the screen: it gives commands such as play, take back, hint, move now and
  resign, and is told of each thing that happens. Levels go by time, positions searched or depth.
- The engine runs where you put it in memory: `place.py` places it on your computer, `place.bin` in the C64.
- The interface for C, ACME, KickAssembler and ca65, and a guide: `docs/GETTING-STARTED.md`, `INTEGRATION.md`, `API.md` and `TROUBLESHOOTING.md`.
- `chess.prg`, a plain game of chess against the engine.
- The version, in the last three bytes of the engine's 24 KB.
