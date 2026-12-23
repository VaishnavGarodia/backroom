#pragma once

// Plays two checkpoints of a training run against each other, to show that
// training makes progress. tools/match.cpp plays finished strategies at a table.

#include <cstdint>

#include "blueprint/snapshot.h"
#include "blueprint/trainer.h"

namespace poker {

// The strategy a checkpoint plays: on the first betting round the average
// strategy, later the snapshot average when one is given, and the current
// strategy wherever those have nothing. A sequence the checkpoint never
// reached is played uniformly at random.
struct BlueprintPolicy {
    const BlueprintTrainer* trainer = nullptr;
    const SnapshotAverage* snapshots = nullptr;
    void strategy(const DecisionNode* node, int bucket, double* sigma) const;
};

struct MatchResult {
    double mbb_per_hand = 0;    // how much `first` wins, in thousandths of a big blind per hand
    double standard_error = 0;
    int64_t deals = 0;
    int64_t hands = 0;
};

// Every deal is played once for each way of seating the two strategies with
// at least one seat each, with the same cards, so luck largely cancels.
// Both policies must have been trained on the same game, menu and buckets.
MatchResult play_match(const BlueprintPolicy& first, const BlueprintPolicy& second, int64_t deals, uint64_t seed, int threads);

}  // namespace poker
