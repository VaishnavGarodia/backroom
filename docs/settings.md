# Settings

Every number the code relies on, with where it comes from, and what we chose where
the papers leave something open. "SM" is the supplementary material of Brown &
Sandholm 2019. [papers.md](papers.md) lists the papers.

## The game (SM, "Rules for no-limit Texas hold'em poker")

| Setting | Value |
|---|---|
| Players | 6 |
| Starting stack, every hand | 10,000 chips (100 big blinds) |
| Blinds | 50 / 100 |
| First raise on a round | at least 100 |
| Later raises on a round | at least the size of the previous raise |
| First to act preflop | player 3; later rounds start with player 1 |
| Seats rotate | each hand, player 2 becomes player 1, and so on |

## Blueprint training (SM, "Further details of the blueprint computation algorithm", Algorithm 1)

| Setting | Value |
|---|---|
| Algorithm | external-sampling Monte Carlo CFR |
| Linear discount | every 10 minutes for the first 400 minutes, multiply regrets and average strategy by `(T/10) / (T/10 + 1)`, `T` = minutes elapsed |
| Pruning starts | after 200 minutes |
| Pruned iterations | 95%; the other 5% explore every action |
| Prune threshold | regret below −300,000,000 |
| Never pruned | actions on the river; actions leading directly to a terminal node |
| Regret storage | 4-byte integers |
| Regret floor | −310,000,000 |
| Average strategy | tracked for the preflop round only, updated every 10,000 iterations (`Strategy_Interval`) |
| Postflop blueprint | average of snapshots of the current strategy, one every 200 minutes after the first 800 minutes |
| Memory allocation | per betting sequence, on first visit (preflop allocated up front) |
| Hardware | one 64-core node (4 × 16-core Xeon E5-8860 v3), under 0.5 TB used |
| Total compute | 8 days, 12,400 core-hours |

## Choices the supplement leaves open in Algorithm 1 (ours, `src/cfr/mccfr.h`)

| Question | Choice made |
|---|---|
| Schedule on other hardware | Counted in iterations, not minutes. One iteration is one traversal for every player. |
| Rounding of regret updates | Each update `v(h,a) − v(h)` is rounded to the nearest integer before it is added. |
| Rounding when discounting | Regrets are multiplied by `d` and rounded to nearest; the average-strategy counts are kept as doubles. |
| Regret ceiling | Clamped at the largest 4-byte integer as well as at the floor. |
| "Never pruned" rule | Applied in the pruned traversal exactly as the text states (last betting round; actions that end the hand), although the pseudocode omits it. |
| Decision points never reached by the average-strategy update | Played uniformly. |

## Toy-game settings (ours, `src/cfr/toy_settings.h`)

The paper's numbers cannot be used unchanged on Kuhn and Leduc poker: a
threshold of −300,000,000 is never reached, and an average strategy tracked
only on the first round and only every 10,000 iterations is not enough to
measure convergence. For the toy games:

| Setting | Value |
|---|---|
| Payoff scale | 100 chips per ante, so integer regrets have the same resolution as 100-chip big blinds |
| Average strategy | every round, every iteration |
| Discounting | same share of the run as the paper: every 10/11,520 of the run, for the first 400/11,520 |
| Pruning starts | after the first 200/11,520 of the run |
| Prune threshold / floor | −300 antes / −310 antes |

## Choices the paper leaves open in the full-scale trainer (ours, `src/blueprint/`)

| Question | Choice made |
|---|---|
| Iterations per minute | Not published, so the schedule is restated as shares of the run: discount every 10/11,520 of it for the first 400/11,520, prune after 200/11,520, snapshots every 200/11,520 from 800/11,520 (`src/blueprint/schedule.h`). |
| `Strategy_Interval` | 10,000 iterations as published. Short test runs lower it, since it is the one setting the paper gives in iterations. |
| When chance is sampled | Card by card as the traversal reaches each round, as the pseudocode writes it. Different branches of one traversal see different boards. |
| A traverser who folds | Their value is what they have put in; the rest of the hand is not played out (the pseudocode plays it out with action 0, to the same value). |
| Threads | All threads update one table without locks. A regret update lost to a race is accepted. |
| Discounting with threads | All threads stop at the iteration a discount is due, the table is scaled, and they restart. |
| Average-strategy counts | 4-byte floats, first round only. |
| Snapshots | One file holding the running sum of the current strategy on later rounds, in steps of 1/255, rewritten at each snapshot. A sequence first reached after earlier snapshots counts as uniform in them. |
| First snapshot | At the 800-minute mark itself. |
| Where a sequence's memory comes from | Per-thread blocks that are never returned; a sequence's regrets are taken when it is first reached. |

## Abstraction (SM, "Further details of the abstraction algorithm")

| Setting | Value |
|---|---|
| Preflop card buckets | 169 (lossless) |
| Flop / turn / river buckets, blueprint | 200 each |
| Bucketing method, blueprint | k-means on domain-specific features (Johanson et al. 2013) |
| Search buckets, later rounds | 500 per round, built separately per flop, potential-aware with earth mover's distance (Brown et al. 2015; Ganzfried & Sandholm 2014) |
| Search, current round | lossless |
| Raise sizes | fractions of the pot; 1 to 14 per decision in the blueprint |
| Preflop menu | fine-grained (exact sizes unpublished) |
| Flop menu | coarser (exact sizes unpublished) |
| Turn and river, first raise | 0.5 pot, 1 pot, all-in |
| Turn and river, later raises | 1 pot, all-in |
| Search raise sizes | 1 to 6 |
| Fold and call | always included when legal |
| Betting sequences in the blueprint | 664,845,654, of which 413,507,309 were visited |
| Betting sequences per search subgame | 100 to 2,000 |
| Distinct hands per round | 169; 1,286,792; 55,190,538; 2,428,287,420 |

## Bet menu: measured and chosen (ours, `menus/paper.menu`)

Pot fractions Pluribus used in the published hands, as a share of the pot
after calling. Preflop play comes from the blueprint, so these are close to
its menu; later rounds come from search and are shown for reference only.

| Decision | Pluribus raises | Most used fractions (count) |
|---|---|---|
| Preflop, first raise | 1,455 | 0.4 (572), 0.5 (469), 0.6 (224), 0.75 (106), 1.0 (32) |
| Preflop, second raise | 298 | 2.0 (67), 1.5 (40), 1.0 (38), 0.75 (36), 1.25 (23) |
| Preflop, third raise | 53 | spread from 0.45 to 1.2 |
| Flop, first raise | 570 | 0.5 (380), 1.0 (111), 0.25 (52), 2.0 (27) |
| Turn, first raise | 365 | 0.5 (130), 0.25 (115), 1.0 (60) |
| River, first raise | 262 | 0.5 (117), 0.75 (43), 1.0 (42) |

| Question the paper leaves open | Choice made |
|---|---|
| What a pot fraction is measured against | The pot after the raiser calls, so 1.0 is the usual pot-sized raise. This makes 0.4 / 0.5 / 0.6 the opening raises to 200 / 225 / 250 seen in the logs. |
| Preflop sizes | First raise 0.4, 0.5, 0.6, 0.75, 1. Second 0.75, 1, 1.5, 2. Third 0.5, 1, all-in. Later 1, all-in. |
| Flop sizes | Same as the turn and river: 0.5, 1, all-in, then 1, all-in. |
| A size below the legal minimum raise | Becomes the minimum raise. |
| A size at or above the stack | Becomes all-in. Sizes that coincide are offered once. |
| A raise nobody could call | Not offered. |
| What an "action sequence" is | Any betting history, ending at a decision or ending the hand. |

## Bucketing features (Johanson et al. 2013; Ganzfried & Sandholm 2014)

| Setting | Value |
|---|---|
| Flop and turn feature | histogram of final (river) win probability over all rollouts |
| Histogram resolution | 50 bins of width 0.02 (common practice) |
| Flop and turn distance | earth mover's distance (one pass for 1-D histograms) |
| River feature | win probability against each of 8 opponent preflop-hand clusters (Johanson Table 1) |
| River distance | Euclidean |
| Clustering | k-means, k-means++ initialization, multiple restarts, triangle-inequality pruning |
| Recall | imperfect: buckets on a round ignore earlier-round buckets |

## Choices the papers leave open in the bucketing (ours, `src/abstraction/`)

| Question | Choice made |
|---|---|
| Which hands are clustered | Every suit-isomorphic hand, weighted by how many real hands it stands for. Flop: 1,286,792. Turn: 13,960,050. River: 123,156,254. |
| Why the turn and river counts are below the supplement's | The supplement counts hands with the order of the board cards kept (55,190,538 and 2,428,287,420). The features do not depend on that order, so the tables are indexed with the board as an unordered set. The indexer reproduces the supplement's counts for the ordered shapes. |
| River: all hands or a sample | Centers are fitted on a random 10 million hands, then every hand is assigned. Fitting on all 123 million changed the mean distance by 0.7%, the same as changing the seed. |
| Histogram bins | 50 of width 0.02; a tie counts as half a win. |
| Cluster center | Weighted mean of the member histograms (Johanson et al.), not the median. |
| Starting centers | k-means++ on a random 200,000 hands; flop keeps the best of 5 runs, turn and river the best of 3. |
| Stopping rule | When an iteration improves the mean distance by less than 0.01%. |
| Triangle-inequality pruning | Not used; a full build takes about 15 minutes on ten cores without it. |
| River feature precision | Stored in 1/255 steps. |
| Opponent clusters | Table 1 of Johanson et al., copied as printed. |

## Real-time search (SM, "Further details of the real-time search algorithm", Algorithm 2)

| Setting | Value |
|---|---|
| Used on | flop, turn, river always; preflop only if an opponent's raise is more than 100 chips from any blueprint size and at most 4 players remain |
| Otherwise preflop | randomized pseudo-harmonic action translation |
| Subgame root | start of the current betting round |
| Beliefs | probability over the 1,326 hole-card pairs per player, Bayes-updated from the blueprint or the previous search |
| Depth, preflop search | to the start of the flop |
| Depth, flop search with more than 2 players | to the start of the turn, or right after the second raise, whichever is earlier |
| Depth, all other cases | to the end of the game |
| Continuation strategies at leaves | 4: blueprint; fold probability ×5; call probability ×5; raise probabilities ×5 (each renormalized) |
| Leaf strategies storage | one sampled action per abstract information set |
| Off-menu opponent action | added to the subgame, which is re-solved from the root |
| Own past actions | frozen for the actual hand only |
| Action played | from the final iteration's strategy; beliefs updated with the weighted average |
| Leaf mapping for off-tree histories | deterministic pseudo-harmonic translation |
| Solver | Monte Carlo Linear CFR for large or early subgames; vector-based Linear CFR sampling board cards otherwise |
| Hardware | 28 cores (2 × 14-core Xeon E5-2695 v3), under 128 GB |
| Time per search | 1 to 33 seconds; about 20 seconds per hand overall |

## Action translation (Ganzfried & Sandholm 2013)

A bet `x` between menu sizes `A < B`, all as fractions of the pot, maps to `A`
with probability

```
f(x) = (B − x)(1 + A) / ((B − A)(1 + x))
```

and to `B` otherwise.

## Thresholding and purification (Ganzfried, Sandholm & Waugh 2012): not used

The Pluribus paper and its supplement do not mention leaving out a strategy's rarely
taken actions at play time. The engines play the trained probabilities as they are.

## Published results to compare against (paper and SM)

| Measure | Value |
|---|---|
| 5 humans + 1 bot | +47.7 mbb/hand, standard error 25.0, after AIVAT |
| 1 human + 5 bots | +32.7 mbb/hand, standard error 14.9, after AIVAT |
| AIVAT variance reduction | about a factor of 9 |
| Limping | discarded by the blueprint for every seat except the small blind |

## Measured from the published hand logs (our own parse, `data/5H1AI_logs`)

| Measure | Value |
|---|---|
| Hands | 10,000 |
| Hands reaching the flop | 5,338 |
| Flops with 2 / 3 / 4 players | 4,789 / 513 / 36 |
| Most common Pluribus opening raises (total chips) | 200, 225, 250 |
| Pluribus raw chip result | −70,864 chips (before any variance reduction) |
