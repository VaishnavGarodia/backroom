#pragma once

// A trained strategy in the compact form the player reads: one byte per
// (betting sequence, bucket, action), holding the probability in steps of
// 1/255. No regrets and no tree; the tree is rebuilt from the game and the
// bet menu, which give the same sequences in the same order every time.
//
// Decisions are numbered by walking the menu's betting tree depth first,
// actions in menu order. The block for a decision holds
// buckets(round) * actions bytes: probability[bucket * actions + action].

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "abstraction/bet_menu.h"
#include "abstraction/bucketer.h"
#include "blueprint/match.h"

namespace poker {

// Writes the strategy `policy` plays. Returns false and sets `error` on failure.
bool export_blueprint(const BlueprintPolicy& policy, const std::string& path, std::string* error);

class BlueprintFile {
public:
    struct Decision {
        uint64_t offset = 0;        // of this decision's block in the file's data
        uint8_t street = 0;
        uint8_t num_actions = 0;
        int32_t child[16];          // index of the decision each action leads to, or -1 when the hand ends
    };

    // Maps the file and rebuilds the tree. `menu` must be the menu the
    // strategy was trained with; `bucket_counts` the buckets per round.
    static std::optional<BlueprintFile> open(const std::string& path, const GameConfig& game, const BetMenu& menu,
                                             const int bucket_counts[kNumStreets], std::string* error);
    BlueprintFile(BlueprintFile&& other) noexcept;
    BlueprintFile(const BlueprintFile&) = delete;
    ~BlueprintFile();

    const Decision& root() const { return decisions_[0]; }
    const Decision& decision(int index) const { return decisions_[static_cast<size_t>(index)]; }
    size_t num_decisions() const { return decisions_.size(); }

    // The probabilities at a decision for a bucket. They sum to 1.
    void strategy(const Decision& decision, int bucket, double* sigma) const;

    // Brings the blocks of every decision on the rounds up to and including
    // `last_street` into memory, and returns how many bytes that is. The
    // file is mapped, so after the machine starts none of it is in memory
    // and a block waits on the disk the first time a hand needs it: working
    // out one hand's ranges then took most of a decision's time.
    // With `ask_ahead` the system is also told to
    // fetch each block whole before it is touched; say so the first time,
    // not on later calls that only keep the blocks from being dropped
    // again. Safe while other threads read the file.
    size_t preload(int last_street, bool ask_ahead) const;

private:
    BlueprintFile() = default;
    std::vector<Decision> decisions_;
    uint32_t buckets_[kNumStreets] = {};
    const uint8_t* data_ = nullptr;
    size_t mapped_bytes_ = 0;
    void* mapping_ = nullptr;
};

}  // namespace poker
