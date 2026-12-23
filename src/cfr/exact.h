#pragma once

// Exact evaluation of a strategy by walking the whole game tree. Only usable
// on toy games, where the tree is small enough to enumerate; this is what
// tells us whether the trainer found the right answer.
//
// A policy is any callable `(const State&, int num_actions, double* probs)`.

#include <cstdint>
#include <unordered_map>
#include <utility>
#include <vector>

namespace poker {

// Expected payoff of every player, in chips, when all follow `policy`.
template <class Game, class Policy>
std::vector<double> expected_values(const Game& game, const Policy& policy) {
    using State = typename Game::State;
    const int n = game.num_players();
    std::vector<double> total(n, 0.0);
    auto walk = [&](auto&& self, const State& s, double reach) -> void {
        if (game.is_terminal(s)) {
            for (int p = 0; p < n; ++p) total[p] += reach * game.utility(s, p);
        } else if (game.is_chance(s)) {
            const int outcomes = game.num_chance_outcomes(s);
            for (int k = 0; k < outcomes; ++k) self(self, game.apply_chance(s, k), reach / outcomes);
        } else {
            double probs[16];
            const int actions = game.num_actions(s);
            policy(s, actions, probs);
            for (int a = 0; a < actions; ++a) {
                if (probs[a] > 0) self(self, game.apply(s, a), reach * probs[a]);
            }
        }
    };
    walk(walk, game.root(), 1.0);
    return total;
}

namespace detail {

template <class Game, class Policy>
class BestResponse {
public:
    using State = typename Game::State;

    BestResponse(const Game& game, const Policy& policy, int player) : game_(game), policy_(policy), me_(player) {
        collect(game_.root(), 1.0);
    }

    double value() { return value(game_.root()); }

private:
    // Groups the responder's decision nodes by what the responder can see,
    // each with the probability that chance and the others lead there.
    void collect(const State& s, double reach) {
        if (game_.is_terminal(s)) return;
        if (game_.is_chance(s)) {
            const int outcomes = game_.num_chance_outcomes(s);
            for (int k = 0; k < outcomes; ++k) collect(game_.apply_chance(s, k), reach / outcomes);
            return;
        }
        const int actions = game_.num_actions(s);
        if (game_.player_to_act(s) == me_) {
            members_[game_.infoset_key(s)].emplace_back(s, reach);
            for (int a = 0; a < actions; ++a) collect(game_.apply(s, a), reach);
        } else {
            double probs[16];
            policy_(s, actions, probs);
            for (int a = 0; a < actions; ++a) {
                if (probs[a] > 0) collect(game_.apply(s, a), reach * probs[a]);
            }
        }
    }

    double value(const State& s) {
        if (game_.is_terminal(s)) return game_.utility(s, me_);
        if (game_.is_chance(s)) {
            const int outcomes = game_.num_chance_outcomes(s);
            double sum = 0;
            for (int k = 0; k < outcomes; ++k) sum += value(game_.apply_chance(s, k));
            return sum / outcomes;
        }
        if (game_.player_to_act(s) == me_) return value(game_.apply(s, best_action(s)));
        double probs[16];
        const int actions = game_.num_actions(s);
        policy_(s, actions, probs);
        double sum = 0;
        for (int a = 0; a < actions; ++a) {
            if (probs[a] > 0) sum += probs[a] * value(game_.apply(s, a));
        }
        return sum;
    }

    // The one action that is best across every node the responder cannot
    // tell apart from `s`.
    int best_action(const State& s) {
        const uint64_t key = game_.infoset_key(s);
        if (const auto it = choice_.find(key); it != choice_.end()) return it->second;
        const int actions = game_.num_actions(s);
        int best = 0;
        double best_value = 0;
        for (int a = 0; a < actions; ++a) {
            double sum = 0;
            for (const auto& [member, reach] : members_[key]) sum += reach * value(game_.apply(member, a));
            if (a == 0 || sum > best_value) best = a, best_value = sum;
        }
        choice_[key] = best;
        return best;
    }

    const Game& game_;
    const Policy& policy_;
    int me_;
    std::unordered_map<uint64_t, std::vector<std::pair<State, double>>> members_;
    std::unordered_map<uint64_t, int> choice_;
};

}  // namespace detail

// The most `player` can win, in chips, against the others playing `policy`.
template <class Game, class Policy>
double best_response_value(const Game& game, const Policy& policy, int player) {
    return detail::BestResponse<Game, Policy>(game, policy, player).value();
}

// How much the players could gain in total by each switching to a best
// response. Zero exactly at an equilibrium.
template <class Game, class Policy>
double nash_conv(const Game& game, const Policy& policy) {
    const std::vector<double> values = expected_values(game, policy);
    double total = 0;
    for (int p = 0; p < game.num_players(); ++p) total += best_response_value(game, policy, p) - values[p];
    return total;
}

// OpenSpiel's exploitability: nash_conv per player, here in antes.
template <class Game, class Policy>
double exploitability(const Game& game, const Policy& policy) {
    return nash_conv(game, policy) / game.num_players() / game.chips_per_ante();
}

}  // namespace poker
