#pragma once

// What sits in a seat. The table knows nothing about engines or strategies:
// it hands a seat everything that seat is allowed to know about the hand and
// gets an action back. How a player arrives at the action (one engine, a
// choice among engines, a fixed rule, a person at a browser) is its own
// business.

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "core/card.h"
#include "game/hand_state.h"
#include "player/policy_trace.h"

namespace poker {

// Seats in a hand are numbered by position: 0 is the small blind, 1 the big
// blind, and so on round the table. With two players the small blind is the
// button.
struct DecisionRequest {
    uint64_t hand_number = 0;
    uint64_t table = 0;                 // which table, for a player serving several at once (see agents/remote.h)
    int table_seat = 0;                 // the chair, fixed across hands
    bool numbered = true;               // false when the caller gave no hand number: hand_number then says nothing
    int position = 0;                   // the seat's number in this hand
    GameConfig game;                    // players dealt in and the blinds
    std::vector<int> stacks;            // chips at the start of the hand, by position
    std::array<Card, 2> hole{};
    std::vector<Card> board;            // the board cards dealt so far
    std::vector<Action> history;        // every action so far, in order
    const HandState* state = nullptr;   // the hand as it stands: the same facts, ready to query
    // How long the caller allows for this decision, in milliseconds; zero
    // where it does not say. The engine decides how long to think between
    // the least and `think_ms`, and goes past `think_ms`, up to
    // `think_bank_ms`, only when it must (search/search_hand.h).
    int think_min_ms = 0, think_ms = 0, think_bank_ms = 0;
};

class SeatPlayer {
public:
    virtual ~SeatPlayer() = default;
    virtual std::string name() const = 0;
    // Must return an action; the table replaces an illegal one (see Table).
    virtual Action decide(const DecisionRequest& request) = 0;
    // Which engine answered the last decide(), for the hand record. Empty for
    // players that use none.
    virtual std::string last_engine() const { return ""; }
    // Empty means this player has no distribution telemetry; never invent one.
    virtual const PolicyTrace& last_policy() const { static const PolicyTrace empty; return empty; }
};

}  // namespace poker
