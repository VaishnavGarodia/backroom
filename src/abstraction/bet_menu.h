#pragma once

// The action abstraction: which raise sizes a player may choose from at each
// decision. Fold and call are always offered when legal. A raise size is
// written in one of three ways:
//
//   0.5 or 2/3   a fraction of the pot, where "the pot" is what it would be
//                after the player calls, so 1 is the usual pot-sized raise
//   3x           a multiple of the wager being faced: raise to three times
//                the current bet of this round (before the flop the big
//                blind is the first wager, so 3x opens to three big blinds)
//   allin        all remaining chips
//
// A menu is read from a small text file (menus/*.menu):
//
//   # round  raise-in-round: sizes
//   turn 1: 0.5 1 allin      the first raise of the turn
//   turn 2+: 1 allin         every later raise of the turn
//   turn 4+:                 (a row with no sizes: no further raises allowed)

#include <array>
#include <optional>
#include <string>
#include <vector>

#include "game/hand_state.h"

namespace poker {

struct RaiseSizes {
    std::vector<double> pot_fractions;
    std::vector<double> wager_multiples;
    bool all_in = false;
};

class BetMenu {
public:
    static std::optional<BetMenu> parse(const std::string& text, std::string* error);
    static std::optional<BetMenu> load(const std::string& path, std::string* error);

    // The sizes offered for the next raise on `street` after `raises` raises.
    const RaiseSizes& sizes(int street, int raises) const;

    // The abstract actions at `state`: fold if there is something to call,
    // call, then the distinct legal raises from smallest to largest.
    //  - A size below the legal minimum becomes the minimum raise.
    //  - A size at or above the player's stack becomes all-in.
    //  - No raise is offered when nobody could call it.
    void actions(const HandState& state, std::vector<Action>& out) const;

    // A number that changes whenever the menu does, to tie saved training
    // state to the menu it was trained with.
    uint64_t fingerprint() const;

    // Most actions offered at any one decision, a bound for array sizes.
    int max_actions() const;

private:
    std::array<std::vector<RaiseSizes>, kNumStreets> streets_;
};

}  // namespace poker
