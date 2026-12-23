#pragma once

// Card buckets made for one subgame: the later betting rounds of a search
// that starts on this flop (or this turn).
//
// The blueprint's buckets are shared by every board there is. A search knows
// its board, so it can afford to tell hands apart far more finely on the
// rounds still to come: the paper uses 500 buckets a round, "determined
// separately for each flop" with a potential-aware method
// (docs/settings.md). These are built the same way in spirit, at the
// table, in a fraction of a second:
//
//   - River: a hand's chance of winning against the hands the players can
//     hold (their ranges at the start of the subgame, added together), cut
//     into buckets holding equal shares of those hands.
//   - Turn: the same chance averaged over the river cards, and how much it
//     swings from one river card to another (a made hand and a draw of equal
//     average strength swing differently): cut first by the average, then
//     within each slice by the swing.

#include <array>
#include <cstdint>
#include <vector>

#include "core/card.h"
#include "search/subgame.h"

namespace poker {

class SubgameBuckets {
public:
    // `board` holds the three or four cards at the start of the subgame and
    // `ranges` one range per seat (all-zero for a seat that has folded).
    SubgameBuckets(const Card* board, int board_cards, const std::vector<Range>& ranges, int buckets, int threads = 1);

    int root_street() const { return root_street_; }
    int num_buckets(int street) const { return street == 2 ? turn_buckets_ : river_buckets_; }
    // The bucket of a hand on a round after the subgame's first. `board` is
    // all five cards; only the ones for that round are read.
    int bucket(int street, int pair, const Card* board) const {
        if (street == 2) return turn_[static_cast<size_t>(board[3]) * kNumHoleCardPairs + static_cast<size_t>(pair)];
        const int runout = root_street_ == 1 ? runout_[board[3]][board[4]] : board[4];
        return river_[static_cast<size_t>(runout) * kNumHoleCardPairs + static_cast<size_t>(pair)];
    }

private:
    int root_street_ = 1;
    int turn_buckets_ = 0, river_buckets_ = 0;
    std::array<std::array<int16_t, kNumCards>, kNumCards> runout_{};  // from the flop: (turn, river) to a row of river_
    std::vector<int16_t> turn_;   // [turn card][hand]
    std::vector<int16_t> river_;  // [runout][hand]
};

}  // namespace poker
