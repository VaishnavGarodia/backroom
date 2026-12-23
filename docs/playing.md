# Playing

## Players and engines

An **engine** is one trained strategy and how it searches: `engines/<name>/engine.txt`.
A **player** says which engine answers which hands: `players/<name>.txt`.

| Player | What it does |
|---|---|
| `six-100bb-river-search` | The full strategy, with every river searched |
| `six-100bb` | The same strategy as trained, without search |
| `six-small` | The small strategy of [training.md](training.md), once you have trained it |
| `call`, `fold`, `random`, `rules` | Built in: simple opponents that need no strategy |

`src/agents/players.h` and `src/agents/engine.h` describe every setting. To play a
strategy you trained yourself, copy an engine folder and point `blueprint` and
`tables` at your files.

The strategy plays best with six players and 100 big blinds. With fewer players the
empty seats count as folded.

## In the browser

```bash
make table
```

The table is for your own machine only. It sends the page every card once a hand is
over and does not check who is asking, so do not put it on the internet.

## On a smaller machine

The search settings are for 16 cores with 32 threads. On fewer, lower
`search_turn_threads` and `search_sampled_threads` in the engine file to the threads
you have, and raise the times to get the same amount of work done.

The strategy file is read from disk as it is needed, so a fast disk helps.

## Matches

```bash
build/match --players six-100bb-river-search,rules,rules,rules,rules,rules --hands 1000 --stacks reset
```

It prints the result with its error bars, and replays every hand through the rules to
check it. `build/evaluate_multi` measures what search adds with far less luck in the
result, by playing every deal twice with the same cards.

The top of each file in `tools/` gives its options.

## From another program

`build/engine_server` reads one decision a line as JSON and answers a line.
`web/engine_api.py` puts it on the network behind a key. `src/agents/remote.h`
describes the request:

```json
{"player":"six-100bb","players":6,"position":2,"small_blind":50,"big_blind":100,"stack":10000,"stacks":"10000 10000 10000 10000 10000 10000","hole":"As Kd","board":"","history":""}
```

`position` 0 is the small blind. In `history`, `f` is a fold, `c` a check or call, and
`r300` a raise to 300 chips in all this hand.
