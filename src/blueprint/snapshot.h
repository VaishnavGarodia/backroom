#pragma once

// The blueprint's strategy after the first betting round is the average of
// snapshots of the current strategy taken at intervals late in training
// (supplement, "Further details of the blueprint computation algorithm").
// The paper keeps that average on disk, not in memory. Here it is one file
// holding a running sum, rewritten each time a snapshot is added.

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "blueprint/trainer.h"

namespace poker {

// Adds the trainer's current strategy on rounds after the first to the
// running sum in `path`, creating the file for the first snapshot.
// Probabilities are stored in steps of 1/255. A sequence first reached after
// earlier snapshots counts as having been uniform in them, which is what its
// strategy was.
bool add_snapshot(const BlueprintTrainer& trainer, const std::string& path, std::string* error);

// The summed snapshots, read back alongside the tree of a trainer loaded
// from the same run.
class SnapshotAverage {
public:
    static std::optional<SnapshotAverage> load(const BlueprintTrainer& trainer, const std::string& path, std::string* error);

    int snapshots() const { return count_; }
    // False for the first betting round and for sequences the file lacks.
    bool strategy(const DecisionNode* node, int bucket, double* sigma) const;

private:
    int count_ = 0;
    std::unordered_map<const DecisionNode*, std::vector<uint16_t>> sums_;
};

}  // namespace poker
