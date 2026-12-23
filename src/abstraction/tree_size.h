#pragma once

// Counts the betting tree a menu produces, without storing it. Different
// betting histories that start a betting round in the same state (same
// players left, same chips in) have identical futures, so each such state is
// counted once and reused.

#include <array>
#include <cstdint>

#include "abstraction/bet_menu.h"

namespace poker {

struct TreeSize {
    // Per betting round: histories that end at a decision, the actions
    // available summed over those decisions, and histories that end the hand.
    std::array<uint64_t, kNumStreets> decisions{};
    std::array<uint64_t, kNumStreets> actions{};
    std::array<uint64_t, kNumStreets> terminals{};
    uint64_t distinct_states = 0;  // distinct states at the start of a round

    uint64_t total_decisions() const { return decisions[0] + decisions[1] + decisions[2] + decisions[3]; }
    uint64_t total_terminals() const { return terminals[0] + terminals[1] + terminals[2] + terminals[3]; }
    // Every betting history, whether it ends at a decision or ends the hand.
    uint64_t total_sequences() const { return total_decisions() + total_terminals(); }
};

TreeSize count_tree(const GameConfig& game, const BetMenu& menu);

// The same count by walking every history one at a time. Only for small
// games; used to check count_tree.
TreeSize count_tree_slowly(const GameConfig& game, const BetMenu& menu);

}  // namespace poker
