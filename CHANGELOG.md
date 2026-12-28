# Changelog

[cog](https://docs.cocogitto.io) writes this file from the commits, and the numbers follow
[Semantic Versioning](https://semver.org/spec/v2.0.0.html).

- - -
## v1.1.0 - 2026-12-28
#### Features
- the game for the Plus/4 is in the release (#11) - (7820899) - Barry Walker, *Claude Opus 5.6*
- a game of chess on the Plus/4 (#7) - (fc6da9c) - Barry Walker, *Claude Opus 5.6*, *Claude Opus 5.6*, *Claude Opus 5.6*
#### Documentation
- another chess program for the C64 is called Caissa too (#9) - (95c1ba7) - Barry Walker, *Claude Opus 5.6*
- plan Caïssa Classic and include the runnable classical evaluation probe - (ea2af40) - Barry Walker
- plan the Commodore Plus/4 port using the shared Caïssa engine - (4840508) - Barry Walker
#### Tests
- a match against Caissa 5.2 (#10) - (5b01842) - Barry Walker, *Claude Opus 5.6*
- perft of the assembly, as deep as that of the model (#8) - (3521116) - Barry Walker, *Claude Opus 5.6*
#### Build system
- copy cog.toml into the tree that coverage tests (#5) - (2c5bc89) - Barry Walker, *Claude Opus 5.6*
- make bump makes the next version from the commits (#4) - (76b7784) - Barry Walker, *Claude Opus 5.6*

- - -

## [1.0.0] - 2026-12-27

The first release: a chess engine written in 6502 assembly.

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
