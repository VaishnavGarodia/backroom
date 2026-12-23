#pragma once

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/card.h"
#include "game/hand_state.h"

namespace poker {

// One hand from the published Pluribus logs. The line format is described in
// data/5H1AI_logs/README.txt:
//   STATE:<index>:<actions>:<hole cards>/<board>:<payoffs>:<names>
struct LoggedHand {
    int index = 0;
    std::string actions;
    std::vector<std::array<Card, 2>> hole;  // one pair per seat, small blind first
    std::vector<Card> board;                // zero, three, four or five cards
    std::vector<double> payoffs;
    std::vector<std::string> names;
};

// Parses one "STATE:" line. Returns nothing and fills *error if it is malformed.
std::optional<LoggedHand> parse_logged_hand(std::string_view line, std::string* error);

// Plays the logged actions through the engine and returns the payoffs the
// engine computes. Returns nothing and fills *error if an action is illegal,
// the betting rounds do not line up with the engine's, or the hand does not
// end where the log ends.
std::optional<std::vector<double>> replay_logged_hand(const LoggedHand& hand, const GameConfig& config,
                                                      std::string* error);

}  // namespace poker
