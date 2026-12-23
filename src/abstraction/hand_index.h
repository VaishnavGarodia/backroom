#pragma once

// Suit-isomorphic hand indexing (Waugh 2013, "A Fast and Optimal Hand
// Isomorphism Algorithm"). Two hands that differ only by a relabelling of the
// suits get the same index, and the indices of a given shape run from 0 to
// size() - 1 with no gaps.
//
// A shape is the number of cards dealt in each round. Cards within a round
// are unordered; the rounds themselves are ordered. So {2, 3, 1} tells the
// turn card apart from the flop, while {2, 4} does not.

#include <cstdint>
#include <utility>
#include <vector>

#include "core/card.h"

namespace poker {

class HandIndexer {
public:
    static constexpr int kMaxRounds = 4;

    explicit HandIndexer(std::vector<int> cards_per_round);

    uint64_t size() const { return size_; }
    int num_cards() const { return num_cards_; }

    // `cards` holds num_cards() distinct cards, round by round.
    uint64_t index(const Card* cards) const;

private:
    std::vector<int> cards_per_round_;
    int num_cards_ = 0;
    uint64_t size_ = 0;
    // (the four suits' per-round card counts, largest first) -> first index
    std::vector<std::pair<uint64_t, uint64_t>> offsets_;
};

}  // namespace poker
