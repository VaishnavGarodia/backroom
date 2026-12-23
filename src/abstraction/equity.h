#pragma once

// Showdown strength of every two-card hand on a full five-card board. These
// are the raw numbers the bucketing features are built from.

#include <array>
#include <cstdint>

#include "core/card.h"
#include "core/hand_eval.h"

namespace poker {

inline constexpr int kLiveCards = 47;         // cards not on a five-card board
inline constexpr int kOpponentHands = 990;    // two-card hands from the other 45
inline constexpr int kOpponentClusters = 8;

// All hole-card pairs on one board. `value[i][j]` is the hand made by live
// cards i and j with the board; it is symmetric and the diagonal is unused.
struct RiverTable {
    std::array<Card, kLiveCards> card{};
    HandValue value[kLiveCards][kLiveCards];
};

void fill_river_table(const Card* board, RiverTable& table);

// How the hand of live cards i < j does against all 990 opponent hands: two
// points per opponent hand beaten and one per tie, so 0 to 1,980. Dividing by
// 1,980 gives the win probability with a tie counted as half a win. Filled
// for i < j only.
inline constexpr int kMaxScore = 2 * kOpponentHands;
void river_scores(const RiverTable& table, uint16_t score[kLiveCards][kLiveCards]);

// The same against opponents drawn from each of the eight preflop-hand
// clusters of Johanson et al. 2013, Table 1 (the "OCHS" features).
void river_cluster_equity(const RiverTable& table, float equity[kLiveCards][kLiveCards][kOpponentClusters]);

// Which of the eight clusters a preflop hand belongs to, 0 to 7.
int opponent_cluster(Card a, Card b);

// Slow, direct versions for a single hand, used to check the fast ones.
int hand_score(const Card* hole, const Card* board);  // 0 to kMaxScore
std::array<double, kOpponentClusters> cluster_hand_strength(const Card* hole, const Card* board);

}  // namespace poker
