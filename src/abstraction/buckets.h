#pragma once

// The card abstraction the trainer and the player use: which bucket a hand
// falls in on each betting round. Preflop is the 169 lossless classes; the
// later rounds read the tables written by tools/build_buckets.cpp.

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "abstraction/bucketer.h"
#include "abstraction/hand_index.h"

namespace poker {

inline constexpr int kNumRounds = 4;  // preflop, flop, turn, river
inline constexpr const char* kRoundNames[kNumRounds] = {"preflop", "flop", "turn", "river"};

// One bucket per HandIndexer{2, board cards} index.
struct BucketTable {
    int round = 0;
    int num_buckets = 0;
    std::vector<uint16_t> bucket;  // up to 65,535 buckets

    bool save(const std::string& path) const;
    static std::optional<BucketTable> load(const std::string& path, std::string* error);
};

class CardAbstraction : public Bucketer {
public:
    // Reads flop.buckets, turn.buckets and river.buckets from `directory`.
    static std::optional<CardAbstraction> load(const std::string& directory, std::string* error);

    int num_buckets(int round) const override { return round == 0 ? 169 : tables_[round].num_buckets; }

    // `board` holds the 0, 3, 4 or 5 board cards of `round`, in any order.
    int bucket(int round, const Card* hole, const Card* board) const override;

    const HandIndexer& indexer(int round) const { return indexers_[round]; }

private:
    CardAbstraction();
    std::vector<HandIndexer> indexers_;
    BucketTable tables_[kNumRounds];
};

}  // namespace poker
