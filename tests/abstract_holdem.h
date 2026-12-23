#pragma once

// Hold'em with a bet menu and card buckets, written as a game the reference
// trainer (src/cfr/mccfr.h) can run. Slow and simple on purpose: it exists
// so the full-scale trainer can be checked against the reference one.
// Chance deals one card at a time, hole cards first, then board cards as
// each betting round is reached.

#include <array>
#include <bit>
#include <vector>

#include "abstraction/bet_menu.h"
#include "abstraction/bucketer.h"
#include "game/hand_state.h"

namespace poker {

// A stand-in for real bucket tables: a few buckets from a simple rule.
struct TestBuckets : Bucketer {
    int num_buckets(int round) const override { return round == 0 ? 5 : 4; }
    int bucket(int round, const Card* hole, const Card* board) const override {
        int sum = hole[0] + 3 * hole[1];
        for (int i = 0; i < (round == 0 ? 0 : round + 2); ++i) sum += board[i];
        return sum % num_buckets(round);
    }
};

inline uint64_t path_key(const std::vector<uint8_t>& path, int bucket) {
    uint64_t hash = 1469598103934665603ull;
    for (const uint8_t step : path) hash = (hash ^ (step + 1u)) * 1099511628211ull;
    return hash ^ (static_cast<uint64_t>(bucket) + 1) * 0x9E3779B97F4A7C15ull;
}

struct AbstractHoldem {
    GameConfig game;
    const BetMenu* menu;
    const Bucketer* buckets;

    struct State {
        HandState hand;
        std::vector<uint8_t> path;
        std::array<std::array<Card, 2>, kMaxSeats> hole{};
        std::array<Card, 5> board{};
        int hole_cards = 0, board_cards = 0;
        uint64_t used = 0;
    };

    int num_players() const { return game.num_players; }
    State root() const { return State{HandState(game), {}, {}, {}, 0, 0, 0}; }

    bool is_terminal(const State& s) const {
        return s.hand.is_terminal() && (!s.hand.is_showdown() || s.board_cards == 5);
    }
    bool betting_over(const State& s) const { return s.hand.is_terminal(); }
    bool is_chance(const State& s) const {
        if (s.hole_cards < 2 * game.num_players) return true;
        if (is_terminal(s)) return false;
        static constexpr int kBoard[kNumStreets] = {0, 3, 4, 5};
        return s.board_cards < (s.hand.is_terminal() ? 5 : kBoard[s.hand.street()]);
    }
    int player_to_act(const State& s) const { return s.hand.player_to_act(); }
    int betting_round(const State& s) const { return s.hand.street(); }
    bool is_last_round(const State& s) const { return s.hand.street() == kNumStreets - 1; }
    bool in_hand(const State& s, int player) const { return !s.hand.has_folded(player); }
    double folded_utility(const State& s, int player) const { return -s.hand.committed(player); }

    int num_actions(const State& s) const {
        std::vector<Action> actions;
        menu->actions(s.hand, actions);
        return static_cast<int>(actions.size());
    }
    State apply(State s, int action) const {
        std::vector<Action> actions;
        menu->actions(s.hand, actions);
        s.hand.apply(actions[static_cast<size_t>(action)]);
        s.path.push_back(static_cast<uint8_t>(action));
        return s;
    }

    int num_chance_outcomes(const State& s) const { return kNumCards - std::popcount(s.used); }
    State apply_chance(State s, int outcome) const {
        for (int card = 0;; ++card) {
            if (s.used >> card & 1) continue;
            if (outcome-- != 0) continue;
            s.used |= 1ull << card;
            if (s.hole_cards < 2 * game.num_players) {
                s.hole[static_cast<size_t>(s.hole_cards / 2)][static_cast<size_t>(s.hole_cards % 2)] = static_cast<Card>(card);
                ++s.hole_cards;
            } else {
                s.board[static_cast<size_t>(s.board_cards++)] = static_cast<Card>(card);
            }
            return s;
        }
    }

    double utility(const State& s, int player) const {
        return s.hand.payoffs({s.hole.data(), static_cast<size_t>(game.num_players)}, s.board)[static_cast<size_t>(player)];
    }

    uint64_t infoset_key(const State& s) const {
        const int p = s.hand.player_to_act();
        return path_key(s.path, buckets->bucket(s.hand.street(), s.hole[static_cast<size_t>(p)].data(), s.board.data()));
    }
};

}  // namespace poker
