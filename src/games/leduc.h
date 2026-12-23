#pragma once

// Leduc poker for two to four players, with the same rules as OpenSpiel's
// leduc_poker: a deck of 2(N+1) cards in two suits, one private card each, a
// one-chip ante, and two betting rounds with a public card dealt between
// them. Raises are 2 chips in the first round and 4 in the second, at most
// two per round. A private card that pairs the public card wins; otherwise
// the highest rank wins, and equal ranks split the pot.

#include <array>
#include <cstdint>
#include <string>

namespace poker {

struct Leduc {
    static constexpr int kMaxPlayers = 4;
    enum Move : uint8_t { kFold = 0, kCall = 1, kRaise = 2, kRoundEnd = 3 };

    int players = 2;
    int chip = 100;  // chips per ante; see Kuhn::chip

    struct State {
        std::array<int8_t, kMaxPlayers> hole{};
        std::array<int16_t, kMaxPlayers> paid{};  // in antes
        int8_t board = -1;
        uint8_t dealt = 0;
        uint8_t round = 0;
        uint8_t to_act = 0;
        uint8_t folded = 0;  // bit per player
        uint8_t remaining = 0;
        uint8_t raises = 0;
        uint8_t calls = 0;
        bool terminal = false;
        int16_t stakes = 1;
        uint64_t history = 1;  // base-4 digits (Move) after a leading 1
    };

    int num_players() const { return players; }
    double chips_per_ante() const { return chip; }
    State root() const {
        State s;
        s.remaining = static_cast<uint8_t>(players);
        for (int p = 0; p < players; ++p) s.paid[p] = 1;
        return s;
    }

    bool is_terminal(const State& s) const { return s.terminal; }
    bool is_chance(const State& s) const {
        return !s.terminal && (s.dealt < players || (s.round == 1 && s.board < 0));
    }
    int player_to_act(const State& s) const { return s.to_act; }
    int betting_round(const State& s) const { return s.round; }
    bool is_last_round(const State& s) const { return s.round == 1; }
    bool in_hand(const State& s, int player) const { return !(s.folded >> player & 1); }

    // Legal moves in the order fold, call, raise. Folding is only legal when
    // there is a bet to call.
    int num_actions(const State& s) const { return can_fold(s) + 1 + (s.raises < 2); }
    Move move_for(const State& s, int action) const {
        return static_cast<Move>(action + !can_fold(s));
    }

    State apply(State s, int action) const {
        const Move move = move_for(s, action);
        const int p = s.to_act;
        if (move == kFold) {
            s.folded |= static_cast<uint8_t>(1u << p);
            --s.remaining;
        } else if (move == kCall) {
            s.paid[p] = s.stakes;
            ++s.calls;
        } else {
            s.stakes += s.round == 0 ? 2 : 4;
            s.paid[p] = s.stakes;
            ++s.raises;
            s.calls = 0;
        }
        s.history = s.history * 4 + move;

        const bool round_over = s.raises == 0 ? s.calls == s.remaining : s.calls == s.remaining - 1;
        if (s.remaining == 1 || (round_over && s.round == 1)) {
            s.terminal = true;
        } else if (round_over) {
            s.round = 1;
            s.raises = s.calls = 0;
            s.history = s.history * 4 + kRoundEnd;
            s.to_act = next_player(s, players - 1);
        } else {
            s.to_act = next_player(s, p);
        }
        return s;
    }

    int num_chance_outcomes(const State& s) const { return 2 * (players + 1) - s.dealt; }
    State apply_chance(State s, int outcome) const {
        uint32_t used = 0;
        for (int i = 0; i < s.dealt && i < players; ++i) used |= 1u << s.hole[i];
        for (int card = 0;; ++card) {
            if (used >> card & 1) continue;
            if (outcome-- == 0) {
                if (s.dealt < players) s.hole[s.dealt] = static_cast<int8_t>(card);
                else s.board = static_cast<int8_t>(card);
                ++s.dealt;
                return s;
            }
        }
    }

    double utility(const State& s, int player) const {
        int pot = 0, best = -1, winners = 0;
        for (int p = 0; p < players; ++p) {
            pot += s.paid[p];
            if (!in_hand(s, p)) continue;
            const int strength = hand_strength(s, p);
            if (strength > best) best = strength, winners = 0;
            winners += strength == best;
        }
        const bool won = in_hand(s, player) && hand_strength(s, player) == best;
        return chip * ((won ? static_cast<double>(pot) / winners : 0.0) - s.paid[player]);
    }

    // Suits are kept in the key, as OpenSpiel does, so both implementations
    // learn over the same set of decision points.
    uint64_t infoset_key(const State& s) const {
        return static_cast<uint64_t>(s.hole[s.to_act]) | static_cast<uint64_t>(s.board + 1) << 4 | s.history << 8;
    }

    // "<hole card> <board card or -1> <moves>", e.g. "3 5 rc/cr". Read by
    // scripts/openspiel_reference.py.
    std::string infoset_label(const State& s) const {
        std::string moves;
        for (uint64_t h = s.history; h > 1; h /= 4) moves.insert(moves.begin(), "fcr/"[h % 4]);
        return std::to_string(s.hole[s.to_act]) + " " + std::to_string(s.board) + " " + moves;
    }

private:
    bool can_fold(const State& s) const { return s.stakes > s.paid[s.to_act]; }
    int next_player(const State& s, int after) const {
        for (int i = 1;; ++i) {
            const int p = (after + i) % players;
            if (in_hand(s, p)) return p;
        }
    }
    int hand_strength(const State& s, int p) const {
        const int rank = s.hole[p] / 2;
        return (s.board >= 0 && rank == s.board / 2) ? 100 + rank : rank;
    }
};

}  // namespace poker
