# How it works

Two stages, as in Pluribus. Before play, a strategy for the whole game (the
*blueprint*) is trained by self-play. During play, search works out some of the
decisions again with the real cards, pot and bets.

## Making the game small enough

Six-player no-limit hold'em is far too large to train on directly.

- **Fewer bet sizes** (`src/abstraction/bet_menu.h`, `menus/`). Each decision
  offers a short list of raises. The menu is rebuilt from
  what the paper says and from the sizes Pluribus used in its published hands.
- **Fewer hands** (`src/abstraction/`). Hands that differ only in suits are one
  hand (`hand_index.h`). Similar hands then share a bucket, found by k-means on how
  often a hand wins as the cards still to come fall. There are 169 buckets before
  the flop and 200 on each later round, as in the paper.

## Training

`src/cfr/mccfr.h` is the paper's Algorithm 1 almost line for line: Monte Carlo
counterfactual regret minimization, with early iterations discounted and very bad
actions skipped most of the time. `src/blueprint/trainer.cpp` is the same
algorithm at full size, with many threads on one table. With one thread the two
must produce exactly the same numbers, and a test checks that they do.

Averaging is the paper's: a running average before the flop, and snapshots of the
current strategy after it.

## Playing the trained strategy

`src/player/` follows the hand inside the trained game. A bet of a size the menu
lacks is rounded to one of its neighbours at random, with probabilities from the
pseudo-harmonic rule. That works for sizes near the menu. A bet far off it (more
than twice the largest size known there, less than half the smallest, or an all-in
the menu lacks) brings on a search instead.

## Search

`src/search/` keeps, for every player, how likely each of the 1,326 hands is given
what that player has done. A search builds the rest of the hand from the start of
the current betting round, with the real pot, stacks and bets, and solves it.

| Where | Runs to | Solver |
|---|---|---|
| Two players, turn and river | The end of the hand | `subgame.h`: every hand at once, exact cards |
| More players, turn and river | The end of the hand | `vector_subgame.h`: every hand at once, sampled boards |
| The flop, two players | The end of the hand | `multi_subgame.h`: sampled hands |
| The flop, more players | The next round, or the second raise | The same, with the depth limit below |
| Before the flop | The flop | The same |

**The depth limit.** Where a search stops before the end of the hand, each player
still in chooses one of four ways to play on: the blueprint, or the blueprint
leaning towards folding, calling or raising.

**A bet the solution did not contain** is put into the tree and the round solved again
from its start, with every hand assumed to make that bet a tenth of the time.

**Thinking time** (`adaptive.h`). A search runs for at least a set time, and goes on
while its answer for the hand it holds is still moving.

## Where it differs from Pluribus

- It searches the river always, where search gave a clear gain
  ([results.md](results.md)), and other rounds after a bet far off the menu. Pluribus
  searched every round from the flop on.
- On a round that was searched, the other players' ranges come from the blueprint;
  in the paper they come from the search. `search_ranges search` gives the
  paper's rule.
- The preflop menu has 3 to 5 raise sizes at first; Pluribus had up to 14.

[settings.md](settings.md) has the numbers.
