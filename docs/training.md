# Training

## A small one, in a few minutes

This trains a six-player strategy for stacks of 10 big blinds with 20 hand buckets a
round. It took four minutes with 10 threads on a laptop, after one or two for the card
tables, and beats the built-in `rules` player ([results.md](results.md)). It is for
trying things out.

```bash
make -j8 all
```

```bash
make buckets-small
```

```bash
build/train --out checkpoints/small --players 6 --stack 1000 --tables tables20 --iterations 30000000 --checkpoints 1 --threads 10
```

```bash
mkdir -p blueprints && build/export_blueprint --checkpoint checkpoints/small/latest.checkpoint --snapshots checkpoints/small/snapshots.sum --out blueprints/six-small.blueprint --players 6 --stack 1000 --tables tables20
```

`engines/six-small` and `players/six-small.txt` are set up for that file, so it can be
played at once:

```bash
build/match --players six-small,rules,rules,rules,rules,rules --hands 100000 --stack 1000 --stacks reset
```

It also appears in the browser table (`make table`).

## The published strategy

`six-100bb` uses the paper's menu, 200 buckets a round (`make buckets`) and the paper's
schedule, stated as shares of the run and not in minutes. 140 billion iterations took
about 53 hours on 160 threads; the export then took 28 minutes and 380 GB of memory.

```bash
build/train --out checkpoints/six --players 6 --stack 10000 --iterations 140000000000
```

```bash
build/export_blueprint --checkpoint checkpoints/six/latest.checkpoint --snapshots checkpoints/six/snapshots.sum --out blueprints/six-100bb.blueprint --players 6 --stack 10000
```

`build/tree_size` says how much memory a menu needs before a run is started. A run can
be stopped and taken up again with `--resume`.

## Things to know

- **Card tables and strategies go together.** Building the tables again numbers the
  buckets differently, so a strategy is only good with the tables it was trained on.
- **A bug in training does not crash.** It gives a weaker strategy. After a change to
  `src/cfr` or `src/blueprint`, run `make test` and `make toy-check`. `make
  trainer-check` trains a small three-player game and checks that later checkpoints
  beat earlier ones.
- With one thread a run gives the same result every time. With more it does not,
  because threads update the same table without waiting for each other.
