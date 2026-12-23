#pragma once

// The kinds of hand two hole cards make of a three-card flop, for the tools
// that chart a strategy by kind of hand or script a player by it.

#include <algorithm>
#include <array>

#include "core/hand_eval.h"

namespace poker {

inline const char* const kFlopKinds[] = {"straight or better", "set (pocket pair hit)", "trips (one card + board pair)", "board trips only",
                        "two pair, both cards", "one pair + the board's pair", "overpair", "top pair", "lower pair", "flush draw or open-ender", "nothing"};
inline constexpr int kNumFlopKinds = 11;

// What two hole cards have made of a three-card flop. A hand is credited
// only with what its own cards add: trips or a pair that lie wholly on the
// board are told apart from ones the hole cards make.
inline int flop_kind(const std::array<Card, 2>& hole, const Card* flop) {
    const Card cards[5] = {hole[0], hole[1], flop[0], flop[1], flop[2]};
    const HandCategory made = category_of(evaluate(cards, 5));
    const int h0 = rank_of(hole[0]), h1 = rank_of(hole[1]), f0 = rank_of(flop[0]), f1 = rank_of(flop[1]), f2 = rank_of(flop[2]);
    const bool pocket = h0 == h1;
    const bool board_trips = f0 == f1 && f1 == f2;
    const bool board_pair = !board_trips && (f0 == f1 || f0 == f2 || f1 == f2);
    const auto on_board = [&](int rank) { return (rank == f0) + (rank == f1) + (rank == f2); };
    if (made >= kStraight) return 0;
    if (made == kTrips) {
        if (board_trips) return 3;
        return pocket ? 1 : 2;
    }
    if (made == kTwoPair) return board_pair ? 5 : 4;
    const int top = std::max({f0, f1, f2});
    if (made == kPair) {
        if (pocket) return h0 > top ? 6 : 8;
        if (!board_pair) return h0 == top || h1 == top ? 7 : 8;
        // The pair is on the board: the hand itself has made nothing; fall through to the draws.
    }
    (void)on_board;
    int suits[4] = {}, ranks = 0;
    for (const Card c : cards) ++suits[suit_of(c)], ranks |= 1 << rank_of(c);
    for (int s = 0; s < 4; ++s) {
        if (suits[s] == 4 && (suit_of(hole[0]) == s || suit_of(hole[1]) == s)) return 9;
    }
    // Four ranks in a row, open at both ends (so not using the ace at either end).
    for (int low = 1; low + 3 <= 11; ++low) {
        if ((ranks >> low & 0xF) == 0xF) return 9;
    }
    return 10;
}

// A scripted short stack for measurements: which hands it
// moves all-in with on the flop. "made": top pair or better, or a flush draw
// or open-ender. "any": every hand. Not a way to play; an opponent to test
// against.
inline bool shover_moves_in(const char* range, const std::array<Card, 2>& hole, const Card* flop) {
    if (range[0] == 'a') return true;
    const int kind = flop_kind(hole, flop);
    return kind <= 7 || kind == 9;
}

}  // namespace poker
