# Caïssa tournament features and permanent brain

## Goal

Make Caïssa a stronger engine and a practical competitor in manually operated chess-computer tournaments. Give every Caïssa host access to the same permanent brain (pondering), book and search controls. Provide a minimal C64 tournament host for The Final Frontier and measure the strength gained by pondering on both the neural and classical evaluators.

This plan extends [the Classic plan](CAISSA-CLASSIC-PLAN.md) and [the Plus/4 plan](PLUS4-PORT-PLAN.md). Implement the shared features once, with independent build choices for evaluator, book, table size and platform. The neural engine remains supported. Preserve existing behavior and benchmark settings when the new options are disabled.

## Tournament requirements

Thorsten Czub asked for:

- C64 Ultimate Elite running at 5 MHz, with clocks that keep normal elapsed time.
- 40 moves in 120 minutes (three minutes a move on average). Also offer a fixed 180-second level.
- An optional opening book and permanent brain.
- A warning when a clock expires, with the option to continue playing. He transfers moves manually between physical machines.
- A classical evaluator without a neural network for The Final Frontier (see the separate plan).

Confirm the time control after move 40, how manual transfer time is charged or paused, whether 8 KB RAM is a strict limit, and the eligibility of offline classical weight tuning. The follow-up has been sent. Make these configurable and continue implementing and testing while awaiting clarification. A tournament-eligible build must use the agreed settings. Do not require a PC for the C64 edition.

## Where the features belong

| Responsibility | Implementation |
|---|---|
| Legal moves, search, prediction, speculative search and book lookup | Shared engine and C reference model |
| Start, stop and report a ponder search | Engine API |
| Decide whose turn it is, when to start pondering and when to accept the opponent's move | Host |
| Time allocation, clock periods, manual entry policy and wall-clock reading | Reusable host-side policy and platform timer |
| Cycle-accurate reproduction of both players' thinking time | Match framework |
| Display, keyboard, operator controls and game saving | Tournament host |
| PGN, scheduling, standings and tournament statistics | Match framework and optional future desktop companion |

The engine must remain independent of KERNAL, VIC-II, TED, screen, input, disk and physical clock registers. Keep platform-specific timing and I/O outside it.

## Current implementation and likely integration points

- [Search](../src/search.s) and [C model](../model/search.c) use iterative deepening, existing hash moves and a persistent transposition table. A search returns a best move, depth, score and node count. Do not assume a complete principal variation is already exposed or that a TT entry is a validated next move.
- [Game API](API.md), [game.s](../src/game.s) and [api.s](../src/api.s) expose `go`, `hint`, `play`, `move_now`, `cancel`, `stop` and the hooks. `hint` searches without committing a move. Cancellation does not commit one. The API is synchronous and has strict busy and zero-page rules.
- [examples/game.a](../examples/game.a) already demonstrates background `hint` using `think_ahead`, interruptible on the first key, and retaining the transposition table. This is the simplest starting point. It searches the current opponent-to-move position, rather than exclusively searching the position after a predicted reply. The [graphical C64 example](../examples/chess/chess.c) does not currently do this.
- [Integration guide](INTEGRATION.md) specifically warns that playing a guessed move with the managed API and taking it back with `back` clears the table. Do not use that sequence to implement speculation.
- The engine already supports a 409-position, approximately 2 KB optional book. The shipped graphical CHESS program uses the bookless image; the release includes separate book-enabled core and relocatable images. In the documented 32,000-game test the book did not produce a measurable playing-strength gain. It can still save thinking time and meet the tournament request.
- [Match engine adapters](../tools/match/engines.py) already expose `Engine.predicts` and `push(uci, cost)` for Colossus' permanent brain. [run_match.py](../tools/match/run_match.py) passes the opponent's cost. It currently requires cycle-counted opponents for prediction, so there is a useful existing seam.
- [Clock policy](../tools/match/clock.py) currently assumes 985,248 cycles/s (PAL C64), with cycle-budget allocation and strict flag fall.
- [core_sim.c](../tools/sim/core_sim.c) accounts for move making, search, interrupt overhead and hard limits; its current `JIFFY` is a stock-C64 cycle count. It has 64-bit cycle counters in several places. Audit remaining widths, parsing, timer cadence, timeout and reporting at longer time controls and accelerated speeds.

## 1. Add permanent brain in two stages

### A. Background search baseline

Port the existing assembly example's approach into the new tournament host and into a cycle-budgeted simulator/model command. When the opponent is on move, call a non-playing search on the actual current position, with book lookup disabled for that search so it can do useful work. Preserve TT entries to improve later searches. Keep a stable real-game position when the search returns. The first queued key must interrupt searching promptly and remain available to the operator.

This provides a low-risk baseline for testing whether simply searching from the opponent's perspective helps. Do not mistake the hint returned for Caïssa's next move. Make it optional, initially off in the existing examples and benchmark configurations.

### B. Predict-and-search permanent brain

Implement a genuine engine-level capability, available equally to Classic and the neural build:

1. After selecting a real move, retain the expected opponent reply from the last completed search that justified that move, if a legal reply can be recovered. Investigate a compact principal variation (first two moves suffice) or validated TT-based prediction before committing to a larger PV structure. A missing prediction, interrupted search, book move, TT collision or terminal game must be handled safely. If needed, use part of the opponent-time budget to find a prediction.
2. Enter a speculative position after the expected opponent reply. Search for Caïssa's response using the normal searcher. All cycles spent choosing the prediction and exploring it count toward the opponent-time budget.
3. Stop on incoming move, cancellation, a completed terminal search or a configurable resource limit. While the speculative search is active, its position and score are private to the ponder operation. Do not emit a real-game MOVE/TURN/GAMEOVER or commit a move into the real game log.
4. Unwind to the actual game position on every return path. Process the actual opponent move exactly once using the normal game API. Compare it with the full predicted move (including promotion) against the correct real root position.
5. On a hit, reuse valid searched bounds, move ordering and the last fully completed response for that position if the implementation can prove it valid. Continue normal timed search from the resulting real position. A response may be used only after a legal move is confirmed; never treat a partial iteration or a bound as a completed exact root result.
6. On a miss, discard the speculative root answer, restore all position-dependent state, retain only sound reusable TT/heuristic information, and search the real position normally. Do not use the actual opponent move to select a prediction retroactively.

Prefer the existing synchronous search/callback/cancel machinery first. A true in-flight continuation on a ponder hit could save repeated work but is an optimization to attempt only after measured benefit and safe unwinding. Starting the real search with a warm TT is a valid first implementation.

### API contract

Choose exact names and storage after inspecting the current layout. A conceptual interface is:

- Predicted reply from the last completed real search, with an explicit valid indicator.
- `ponder` (or equivalent) to search speculatively without playing a move. The host supplies the limit/stop mechanism as for normal search.
- Result/counters identifying prediction, elapsed ponder work, completed depth, and hit/miss or no prediction.
- Normal `play` and `go` remain the authoritative operations for the game.

Keep stop/cancel semantics consistent with the existing API, including calls while busy. Preserve existing entry addresses, field offsets, events and generated headers where possible. The current 64-byte parameter block is fully allocated; do not overwrite fields. If new storage or an incompatible layout is needed, add a documented extension or version the ABI, update all bindings, and test existing hosts. Keep the old interface working if feasible.

Audit [layout.inc](../src/layout.inc), [link.ld](../src/link.ld), relocation tools, both evaluator states and all TT sizes. Limit extra per-ply state and measure cycles in the ordinary search. The engine has fixed-size code, evaluation, game, and work regions; adding an API or PV must fit or justify a revised layout. Reuse the existing board and make/unmake machinery; avoid a large second working position unless measurements support it.

### Correctness requirements

- Verify real board, side, king positions, castling rights, en passant, halfmove and repetition history, incremental evaluator, game state, result and move log before/after a speculative command. Search scratch, TT, heuristic storage and documented result fields may change.
- Cover castling, en passant, all promotions, checks, mates, draws, no legal predicted reply, illegal or stale predictions, hash collisions, book hits/misses, cancellation before first legal move, depth/node/time limits, and immediate/interrupted input. Test restoration after prediction hits and misses and repeated ponder calls.
- Cancel or invalidate predictions on new game, takeback, set position, resign, side changes, table reset and any game-state discontinuity. Reinitialize on game start, preserve legitimate game history during play.
- Stop and unwind before calling another game command. Follow the existing hook/IRQ register and zero-page contracts. No reentrant calls or concurrent access to live speculative state.
- Test 0/2/4 KB TT configurations, both evaluators, book on/off, relocated engine images and both supported platforms. The feature should degrade safely when TT is small or absent.
- Preserve the deterministic move, score, nodes, depth and cycle counts of the unmodified engine where practical with pondering disabled. Any unavoidable overhead or change gets a before/after measurement and explanation.

## 2. Share time management between hosts and matches

### Clock policy and CPU speed

- Extract or specify one host-side time-allocation policy based on the existing proven uneven-time and tournament-clock implementation. Use a small portable implementation (C/6502 wrapper as appropriate) and a bit-exact reference in Python or shared test vectors. Keep the game rules separate from clock policy.
- Each side has a configurable clock rate, initial period, moves per period, subsequent periods, remaining time, moves to next control, side to move and flag state. Carry unused time into the next period. Handle the first 40 moves per side, configurable later periods, and imported/opening moves without an off-by-one.
- Offer fixed 180 seconds/move and an actual 40/7200 tournament clock. Transfer unused time and vary the budget by search difficulty using the existing uneven-time rules (stable best move, score trend, trouble and completed iterations). Define soft and hard deadlines, reserve for search cancellation, move application, UI and interrupt costs. Never assume a search ends instantly.
- The current graphical C example has a table of uint8_t seconds capped at 120 and uses a 16-bit jiffy difference. Widen anything needing longer levels and use a monotonic counter for whole-game clocks. At 60 ticks/s, 120 minutes is 432,000 ticks. Prefer 32-bit host timing, atomic multi-byte reads and wrap-safe elapsed arithmetic. Retain short per-search counters only within their proven ranges.
- At 5 MHz, 180 seconds = 900,000,000 cycles; 7,200 seconds = 36,000,000,000 cycles. Use Python integers and at least 64-bit cycle budgets/totals in C simulation, even if a single search currently fits a 32-bit counter. Keep wall time in an appropriate integer or rational unit. No rounding drift across moves or interrupts.
- Keep the real-time source independent of CPU acceleration. Verify the timer on stock PAL/NTSC and the intended Ultimate 64 configuration. The stock simulator's per-jiffy cycle constant cannot be reused unchanged for 5 MHz. Account for fractional tick periods and actual display/interrupt overhead. Test a long-running clock across jiffy wrap and multi-hour controls.
- Separate an engine think deadline from a game-clock flag fall. Provide strict tournament adjudication for reproducible automated matches and an operator mode where expiration warns, records the elapsed time and allows continued legal moves as Thorsten requested. Do not call the engine's terminal `flag` command in warning-only mode. Define what clock goes on after an overrun, and let the operator adjust/confirm the result without silently erasing an overstep.
- Start/stop each clock according to an explicit transfer/pause policy. Pondering uses the **opponent's** running time and must stop or transition as the opponent move arrives. Do not give the engine free calculation time during pauses or disk I/O unless the rules explicitly allow it. Log transfer delays separately where measurable.

### Test cases

Use deterministic fake clocks; do not make tests wait hours. Cover exactly-at-deadline versus late, cancellation reserve, move 39/40/41 for each color, a second period, carryover, partial openings, loading/resuming, clock adjustment, paused time, overrun continuation, midnight/jiffy wrap, PAL/NTSC, 1 MHz and 5 MHz. Compare the policy's outputs in the simulator and the C64/Plus/4 hosts with the same inputs. Verify real hardware timing separately when available.

## 3. Teach the match framework to measure pondering

Extend the existing adapters, line protocols and cycle accounting without invalidating earlier results.

- Make a per-side optional ponder setting and CPU rate explicit in the match specs and recorded settings. Preserve every existing spec's meaning. Add book on/off and evaluator identity to run metadata. The 5 MHz setting must change real-time conversion and tick scheduling, not the amount of work a 6502 instruction represents.
- For an opponent that spends C cycles at rate F, the maximum corresponding ponder budget is elapsed time C/F multiplied by Caïssa's rate (subject to the agreed transfer policy). Do not assume all machines share the same rate. Keep rounding conservative and consistent.
- The existing `push(uci, cost)` seam can implement a deterministic simulation of simultaneous thinking: start from the pre-move position, run the ponder search for only the measured opponent duration, then reveal and apply the move. Isolate the actual move from prediction/search code until the simulated arrival. Parallel host processes are not required to model this accurately. If an adapter cannot supply a credible elapsed duration, disallow the affected pondering comparison with a clear explanation or implement an appropriate adapter; do not fabricate time.
- Count prediction, speculative make/unmake, stop latency, interrupts and opponent move handling in the correct time interval. Record idle CPU if a search finishes early. Ensure move propagation never overwrites the real position or resets the warm table inadvertently (the model adapter currently sends a `position` command before `go`).
- Record per move: real search cycles/time/nodes/depth/score, ponder budget and actual cycles/nodes/depth, predicted/actual move, outcome (hit/miss/no prediction), reused completed work, clocks left and flag status. Record totals and hit rates, including wasted speculation, and separate own-turn time from total computation. The existing equal-time comparison and clock reports must understand per-side Hz and pondering; equal cycles alone are insufficient.
- Unit-test with fake adapters covering different Hz, very fast moves, long moves, early completion, hit/miss, zero-budget, unsupported timing data, time forfeits, stalls and terminal moves. Test serial versus parallel determinism. Test simulator output against the same real engine API and its reference model.

## 4. Ship a minimal C64 tournament host

Create a small dedicated tournament example/program using the shared engine API. It should be convenient on an Ultimate Elite operated alongside a dedicated chess computer. Avoid a new full graphical chess game as the initial deliverable.

- Choose White/Black, evaluator (appropriate build), 40/120 or fixed time, book on/off (if compiled in), permanent brain on/off, and a configurable continuation period.
- Enter opponent moves in coordinate notation, e.g. E2E4; support promotions, illegal-move feedback and editing before commit. Make Caïssa's response large and unambiguous. Include the side to move, move number, both remaining clocks, moves until control, last move, depth/score if requested, and setting indicators. Show a clock warning without ending the game.
- Provide move now, pause/resume, clock adjustment, takeback with correct restoration of clocks, set/start position (FEN if practical), resign/draw/adjudicate, and new game. Keep key input responsive while thinking and pondering. Support manual play and orderly recovery.
- Keep a move log and reproducible game metadata (players, color, starting position, build, settings, result, timestamps or clock values). Allow save/resume including clocks and settings. Export PGN either directly on C64 or from a documented simple log with a companion converter; handle promotions, castling, nonstandard starts, operator adjudications and disk errors. Preserve a completed game before starting a new one.
- Include both a book-enabled and bookless configuration as useful. Book-enabled engine placement currently may put the TT at $C000, where the graphical example's log also lives. Measure/select a non-overlapping map for image, work, table, stack, log, IRQ and UI. Assert placement and exercise it under VICE with sentinel tests. Do not simply toggle the existing host flag with the old memory map.
- Expose a single reproducible build target and release artifact, with a short operator guide and an exact recipe for 5 MHz mode. Test in VICE with the existing host UI testing patterns, both PAL and NTSC as applicable. Verify the target Ultimate configuration on physical hardware before claiming external clock qualification. Keep existing graphical examples and Plus/4 port functional; share portable logic now and adapt the simpler tournament UI to other targets in follow-up work.

## 5. Measure playing strength

Do not change unrelated search heuristics while establishing baselines. Use identical builds/settings except for the feature being tested. Record revision, binary hashes, hardware/simulated timing, table size, book, clock settings, opponent settings, openings and game logs.

| Experiment | Purpose |
|---|---|
| Current engine vs background hint | Establish simplest useful pondering baseline |
| Background hint vs predicted-reply pondering | Measure benefit of the extra complexity |
| Ponder off vs on, neural | Measure strength gain on existing engine |
| Ponder off vs on, Classic | Measure benefit to tournament build |
| Book off vs on, both with real clocks | Measure saved time and playing strength |
| Matched build/settings at 1 MHz vs 5 MHz | Characterize scaling, separate from feature benefit |
| Classic at 5 MHz vs strongest compatible opponents | Establish evidence under tournament conditions |

Begin with small deterministic smoke runs, then paired openings played in both colors. Target 2,000 games (1,000 opening pairs) for each major pondering A/B comparison, using a fixed planned sample or predeclared sequential stopping rule if compute cost warrants it. Perform additional paired checks at tournament time controls. Report score, W/D/L, paired confidence intervals, relative Elo with uncertainty, prediction hit rate, cycles/node, depth, total and own-turn CPU work, clock compliance and any forfeits. Use actual game outcomes rather than assuming extra compute yields a certain Elo gain.

Pondering against a non-pondering build is a deliberate feature ablation, and gives one engine additional work during the other's time. For competitive claims, match both sides' allowable settings and time rules, including their right to ponder. Benchmark both bonus and cost of speculation. Keep the historical results and settings intact.

## 6. Implementation sequence and definition of done

1. **Clock/cycle foundation:** per-side rates, time policy, fake-clock tests and reproducible 180-second/40/120 runs. Existing match results and default semantics unchanged.
2. **Background hint:** non-playing budgeted search, reuse of search state, interruption/restoration tests, baseline A/B run.
3. **Predicted pondering:** engine/C-model contracts, speculation and reporting, hit/miss tests, simulator adapter, measured A/B results. Optimize continuation only when supported by evidence.
4. **Tournament host:** simple keyboard workflow, book-enabled memory placement, clock warning/continuation, logging, save/resume, release package.
5. **Qualification:** neural and Classic variants at default and 5 MHz, the whole existing regression suite, coverage and lint; add direct coverage for new branches. Validate supported hosts in VICE. On physical Ultimate hardware check 40/120 accuracy, background search input responsiveness, manual move transfer and an entire game.
6. **Documentation:** update [API.md](API.md), [INTEGRATION.md](INTEGRATION.md), [TESTING.md](TESTING.md), release instructions, example operator guide, and [RESULTS.md](RESULTS.md) as evidence becomes available. Document clock and memory assumptions, measured results and any unverified hardware or organizer requirements.

Keep changes reviewable and independently testable. Use the repo's existing build, test, lint and coverage gates. A failing or inconclusive strength experiment is useful data; retain the results and revisit the implementation instead of forcing a feature on. The initial product is the tournament host and reusable engine capability.

## Future companion tournament manager

Thorsten has been asked how he schedules, transfers moves, records games, manages clocks and calculates standings. Use his actual workflow to decide whether a separate desktop application is worthwhile. Possible functions include round-robin scheduling, multiple manually operated boards, paired game recording, operator corrections, PGN export, standings and crosstables. Support automated protocol-capable engines and manual input for dedicated chess computers as appropriate, with explicit boundaries: the companion handles exchange and bookkeeping, and all chess searches are performed by the participating machines.

Do not make a desktop companion, network link, or a new tournament format a dependency of the initial C64 host. No assumption yet that Thorsten wants automation of any particular step.
