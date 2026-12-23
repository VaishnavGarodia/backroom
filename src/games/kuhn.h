#pragma once

// Kuhn poker for any number of players, with the same rules as OpenSpiel's
// kuhn_poker: a deck of N+1 cards, one card each, one chip ante, and a single
// betting round in which each player may pass or bet one chip.
//
// Every game in this project that the trainer or the exact evaluator can run
// on exposes the same member functions as this struct.

#include <array>
#include <bit>
#include <cstdint>
#include <string>

namespace poker {

struct Kuhn {
    static constexpr int kMaxPlayers = 6;

    int players = 2;
    // Chips per ante. Regrets are stored as integers, so payoffs are scaled
    // up from the textbook one-chip ante.
    int chip = 100;

    struct State {
        std::array<uint8_t, kMaxPlayers> cards{};
        uint8_t dealt = 0;
        uint8_t length = 0;  // betting actions taken
        uint16_t bets = 0;   // bit i set: the i-th betting action was a bet
    };

    int num_players() const { return players; }
    double chips_per_ante() const { return chip; }
    State root() const { return {}; }

    bool is_chance(const State& s) const { return s.dealt < players; }
    bool is_terminal(const State& s) const {
        if (is_chance(s)) return false;
        if (s.bets == 0) return s.length == players;
        return s.length == std::countr_zero(s.bets) + players;
    }
    int player_to_act(const State& s) const { return s.length % players; }
    int num_actions(const State&) const { return 2; }  // 0 = pass, 1 = bet
    int betting_round(const State&) const { return 0; }
    bool is_last_round(const State&) const { return true; }

    State apply(State s, int action) const {
        if (action == 1) s.bets |= static_cast<uint16_t>(1u << s.length);
        ++s.length;
        return s;
    }

    int num_chance_outcomes(const State& s) const { return players + 1 - s.dealt; }
    State apply_chance(State s, int outcome) const {
        uint32_t used = 0;
        for (int i = 0; i < s.dealt; ++i) used |= 1u << s.cards[i];
        for (int card = 0;; ++card) {
            if (used >> card & 1) continue;
            if (outcome-- == 0) {
                s.cards[s.dealt++] = static_cast<uint8_t>(card);
                return s;
            }
        }
    }

    // A player is out once they pass after someone has bet.
    bool in_hand(const State& s, int player) const {
        if (s.bets == 0) return true;
        const int first = std::countr_zero(s.bets);
        for (int i = first + 1; i < s.length; ++i) {
            if (i % players == player && !(s.bets >> i & 1)) return false;
        }
        return true;
    }

    double utility(const State& s, int player) const {
        int winner = -1, pot = 0, mine = 0;
        for (int p = 0; p < players; ++p) {
            const bool bet = has_bet(s, p);
            const int paid = 1 + bet;
            pot += paid;
            if (p == player) mine = paid;
            if ((s.bets == 0 || bet) && (winner < 0 || s.cards[p] > s.cards[winner])) winner = p;
        }
        return chip * static_cast<double>((winner == player ? pot : 0) - mine);
    }

    uint64_t infoset_key(const State& s) const {
        return s.cards[player_to_act(s)] | uint64_t{s.length} << 8 | uint64_t{s.bets} << 16;
    }

    // "<card> <actions>", e.g. "2 pb". Read by scripts/openspiel_reference.py.
    std::string infoset_label(const State& s) const {
        std::string text = std::to_string(s.cards[player_to_act(s)]) + " ";
        for (int i = 0; i < s.length; ++i) text += (s.bets >> i & 1) ? 'b' : 'p';
        return text;
    }

private:
    bool has_bet(const State& s, int player) const {
        for (int i = player; i < s.length; i += players) {
            if (s.bets >> i & 1) return true;
        }
        return false;
    }
};

}  // namespace poker
