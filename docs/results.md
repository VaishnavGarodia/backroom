# Results

Big blinds per 100 hands (bb/100) with 95% intervals, unless a table says otherwise.
Everything here can be read in the files in [`results/`](../results). All of it is six
players with stacks of 100 big blinds, unless stated.

## What search is worth

`build/evaluate_multi`. Each deal is played twice with the same cards: once with every
seat on the trained strategy, once with one seat searching. Every search ran on one
thread, with far less work than at the table: 200 iterations on a river (about half a
second), 60 on a two-player turn (some two seconds). Files:
[`results/search/six-100bb/`](../results/search/six-100bb).

| Searched | One seat's gain |
|---|---|
| River | **+5.1 ± 1.7** |
| River, the others' raises scaled at random by up to 1.65 times | **+4.6 ± 1.6** |
| River, the others searching it too | **+4.2 ± 2.1** |
| Turn only | +1.1 ± 2.8 |
| Flop only | +0.9 ± 2.8 |
| Flop only, the others' raises scaled as above | −0.6 ± 2.9 |
| Flop, turn and river, ranges carried by the search (the paper's way) | −1.9 ± 4.0 |
| Flop, turn and river, ranges carried by the trained strategy | +3.7 ± 4.0 |

River search is a clear gain, so the engine searches every river. The other seats play
the trained strategy unless the table says otherwise.

## Against simple opponents

`build/match`, one seat of the strategy, without search, against five of one simple
opponent, 100,000 hands. Files:
[`results/six-100bb/`](../results/six-100bb) and
[`results/six-small/`](../results/six-small).

| Strategy | `rules` | Always calls | Random |
|---|---|---|---|
| `six-100bb` | +44.3 ± 5.4 | +651.3 ± 72.6 | +441.1 ± 38.7 |
| `six-small`, 10 big blinds | +6.8 ± 2.4 | | |

## The averaged strategy and the final one

The method's guarantees are about the average, so that is what the published file holds.
Head to head it loses slightly to the last iteration's strategy: −5.0 ± 4.9 thousandths
of a big blind per hand, over 12.4 million hands
([file](../results/six-100bb/training/average_vs_current.txt)).
