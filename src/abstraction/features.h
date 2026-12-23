#pragma once

// The numbers each hand is clustered on, one row per suit-isomorphic hand.
// See docs/settings.md, "Bucketing features".
//
// Rows are indexed by HandIndexer{2, n}: the two hole cards, then the board
// as an unordered set. The features do not depend on the order the board
// cards arrived in, and neither do the buckets (imperfect recall).

#include <cstdint>
#include <vector>

#include "abstraction/hand_index.h"

namespace poker {

inline constexpr int kHistogramBins = 50;

template <class T>
struct Features {
    int dim = 0;
    std::vector<T> rows;          // size() * dim values
    std::vector<uint8_t> weight;  // how many real hands each row stands for
    size_t size() const { return weight.size(); }
};

// Flop and turn: the histogram of the hand's final win probability over all
// ways the remaining board cards can come, 50 bins of width 0.02, stored as a
// running total (bin k holds the number of outcomes in bins 0..k). The sum of
// absolute differences between two such rows is the earth mover's distance
// between the histograms, in units of one outcome moved one bin.
Features<uint16_t> flop_features(int threads);  // 1,081 outcomes per hand
Features<uint8_t> turn_features(int threads);   // 46 outcomes per hand

// River: win probability against each of the eight opponent clusters, scaled
// to 0..255.
Features<uint8_t> river_features(int threads);

// Every set of n cards that is first among its suit relabellings.
std::vector<std::vector<Card>> canonical_boards(int n);

// The same features for one hand, computed directly. For tests and reports.
std::vector<int> equity_histogram(const Card* hole, const Card* board, int board_cards);

}  // namespace poker
