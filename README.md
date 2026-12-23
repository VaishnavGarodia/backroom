# Backroom

A six-player no-limit Texas hold'em bot: the code that trains it, the code that
plays it, and the trained strategy.

It is an independent, from-scratch build of the method published for Pluribus
(Brown and Sandholm, *Science*, 2019): a strategy trained by self-play, then
search during the hand. The original Pluribus code was never released, and
nothing here comes from it.

- **Trained for 140 billion iterations** of self-play, with the trained strategy free to
  download.
- **Searches while it plays**, with the real cards, pot and bets. Searching the river
  adds [5.1 ± 1.7 big blinds per 100 hands](#results).
- **A table in your browser** to play against it and replay every hand.
- **The whole path is here**: train your own, from a run of a few minutes on a laptop to
  the full one.

It runs on macOS and Linux. C++20, no dependencies beyond a compiler and `make`.
Python 3.9 or later, with only its standard library, runs the browser table and
the download.

## Play it

```bash
make -j8 all
```

**The full strategy.** `six-100bb` is for six players at 100 big blinds, with blinds and
no antes. The download is 10 GB and unpacks to 138 GB, so have 150 GB of disk free.
Playing it needs 27 GB of memory, and a fast disk helps.

```bash
python3 scripts/download.py six-100bb
```

```bash
make table
```

Then open http://127.0.0.1:8765. The table plays any mix of people, strategies and
simple scripted players, and replays every hand. Sit down with `six-100bb-river-search`,
which also searches during the hand; `six-100bb` plays the strategy as trained. The
search settings are for a machine with 16 cores; [docs/playing.md](docs/playing.md) says
how to set them for a smaller one.

**A small one, on a laptop.** [docs/training.md](docs/training.md) trains a six-player
strategy for stacks of 10 big blinds in a few minutes, with nothing to download.

## Results

In big blinds per 100 hands (bb/100) with 95% intervals. The raw files are in
[`results/`](results), and [docs/results.md](docs/results.md) has the rest.

**What search adds.** Every deal is played twice with the same cards, once with one seat
searching the river and once without.

| Six players, 100 big blinds: river search over the trained strategy alone | bb/100 | Deals |
|---|---|---|
| [The others play the trained strategy](results/search/six-100bb/river.txt) | **+5.1 ± 1.7** | 300,000 |
| [The others bet sizes it was not trained with](results/search/six-100bb/river_odd_sizes.txt) | **+4.6 ± 1.6** | 300,000 |
| [The others search the river too](results/search/six-100bb/river_others_search_too.txt) | **+4.2 ± 2.1** | 200,000 |

**Against simple scripted players.** One seat of the trained strategy, without search,
against five of the same player, over 100,000 hands each.

| Opponents | bb/100 |
|---|---|
| [`rules`, which raises good hands and folds bad ones](results/six-100bb/vs_rules.txt) | **+44.3 ± 5.4** |
| [Always calls](results/six-100bb/vs_call.txt) | **+651.3 ± 72.6** |
| [Random](results/six-100bb/vs_random.txt) | **+441.1 ± 38.7** |

## Train your own

[docs/training.md](docs/training.md) has the commands, for the small run and
for the full one. The full card tables build in about 15 minutes on ten cores.

## How it works

[docs/how-it-works.md](docs/how-it-works.md) explains the parts and where each
lives. [docs/settings.md](docs/settings.md) lists every number taken from the
papers, and every choice the papers leave open and what we chose.

| Path | What it holds |
|---|---|
| `src/core`, `src/game` | Cards, the hand evaluator, the betting rules |
| `src/games`, `src/cfr` | Small games with known answers, and the training algorithm in its plainest form |
| `src/abstraction` | Grouping similar hands, bet menus |
| `src/blueprint` | The full-size trainer and the strategy files |
| `src/search` | Search during a hand |
| `src/player`, `src/agents`, `src/table` | Playing a strategy, the players, the table |
| `src/io` | Reader for the published Pluribus hands |
| `tools`, `web`, `scripts` | The programs, the browser table, and Python for downloads and analysis |
| `engines`, `players`, `menus` | Which strategy, with which search, plays what |

## Tests

```bash
make -j8 test
```

That takes a few minutes. `make toy-check` trains Kuhn and Leduc poker and
compares the result with the known answer and with OpenSpiel (about five minutes).

## Fair use

This is for research and play-money games. Using a bot, or live help from one, in
a game where the other players have not agreed to it is cheating, and breaks the
rules of every poker site we know of. Please don't.

## Licence

[Apache 2.0](LICENSE). [NOTICE](NOTICE) credits the few pieces that come from
elsewhere, and [docs/papers.md](docs/papers.md) the papers.
