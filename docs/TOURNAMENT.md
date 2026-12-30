# Caïssa for a tournament by hand

A disk for the C64 with the engine, two clocks, and what the engine thinks on the screen. This is a test version: it does not save a game, and the clocks cannot be set by hand. `make tournament` makes it, `build/tournament/caissa.d64`.

`make tournament EVAL=classic` makes the same disk with Caïssa Classic, `build/classic/tournament/caissa.d64`: no neural network, neither in the engine nor in how its opening book was made. Its first screen says "Caissa Classic, tournament".

```
LOAD"*",8,1
RUN
```

At first it asks four things. C, T, P and B change them, RETURN starts the game.

| Key | |
|---|---|
| C | the colour that Caïssa plays |
| T | 40 moves in 2 hours, and then 40 more in 2 hours each time; or about 3 minutes, 1 minute, 30 or 10 seconds a move |
| P | permanent brain: it thinks on your time, too |
| B | the opening book |

## In the game

Type the other side's move as `e2e4` and press RETURN. Castling is the move of the king, `e1g1`. A pawn becomes a queen, or what you add: `e7e8n`. The clock changes sides with RETURN, and when Caïssa has moved. You can type at any time while it is your turn, also while Caïssa thinks.

| Key | |
|---|---|
| SPACE | Caïssa has to move now |
| F1 | take back: its move and yours, or yours alone while it thinks. The clocks stay as they are |
| F3 | pause, and on again; both clocks stand |
| F5 | the list of the moves, and back |
| F7 | a new game, if you press it twice |

When a side is over its time the clock turns red and the game goes on.

## What there is to see

- **I expect e3**: the permanent brain thinks about its answer to this move. When you type a move it says **EXPECTED!** and has won all the time until then, or **SURPRISE!** and begins again.
- **Best**, its score in pawns, and the depth. A score with + is good for Caïssa, whoever is to move. `You:` is what it thinks is your best move, while it has nothing to expect yet.
- **Tries**: the moves that it looks at in this moment.
- **Main line**: the newest is on top, with depth, score and the time of the search. A yellow line with a star has another best move than the one before.
- **The score, move by move**: a bar for each move of Caïssa, up if it was better and down if it was worse.

A main line comes from the engine's table of positions. It ends where the table has forgotten the next move, so it is mostly 3 to 5 moves long, less than the depth.
