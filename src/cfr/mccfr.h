#pragma once

// External-sampling Monte Carlo CFR with negative-regret pruning: Algorithm 1
// of the Pluribus supplement, kept line for line. Function names and the
// order of the branches follow the pseudocode so the two can be read side by
// side. Settings and their sources are in docs/settings.md.
//
// This is the single-threaded reference version. It runs on any game with the
// interface shown in src/games/kuhn.h.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <unordered_map>

#include "cfr/regret_matching.h"
#include "core/rng.h"

namespace poker {

struct MccfrConfig {
    // The paper states its schedule in minutes on 64 cores; here everything is
    // counted in iterations. One iteration traverses once for every player.
    int64_t strategy_interval = 10000;   // update the average strategy every this many iterations
    int average_max_round = 0;           // average strategy tracked up to this betting round
    // Not in the paper. When set, the average strategy is built the way
    // external-sampling MCCFR usually does it (Lanctot et al. 2009): each time
    // a traversal passes through another player's decision, that player's
    // current strategy there is added to their average. UPDATE-STRATEGY is
    // then not run. With two players this average is the strategy that
    // approaches equilibrium; set average_max_round to cover every round.
    bool average_when_others_act = false;
    int64_t prune_after = std::numeric_limits<int64_t>::max();  // pruning allowed once t exceeds this
    double explore_probability = 0.05;   // share of iterations that skip pruning
    int32_t prune_threshold = -300000000;
    int32_t regret_floor = -310000000;
    int64_t discount_interval = 0;       // 0 turns discounting off
    int64_t discount_until = 0;          // discount while t is below this

    // No pruning or discounting, average strategy updated every iteration on
    // every round. The baseline the other settings are compared against.
    static MccfrConfig plain() {
        MccfrConfig c;
        c.strategy_interval = 1;
        c.average_max_round = std::numeric_limits<int>::max();
        return c;
    }
};

template <class Game>
class MccfrTrainer {
public:
    using State = typename Game::State;
    static constexpr int kMaxActions = 16;

    struct Infoset {
        std::array<int32_t, kMaxActions> regret{};
        std::array<double, kMaxActions> average{};  // the paper's phi: action counts
    };

    MccfrTrainer(const Game& game, const MccfrConfig& config, uint64_t seed)
        : game_(game), config_(config), rng_(seed, 0) {}

    // MCCFR-P, lines 8 to 26: runs `iterations` more iterations.
    void run(int64_t iterations) {
        for (const int64_t end = t_ + iterations; t_ < end;) {
            ++t_;
            for (int player = 0; player < game_.num_players(); ++player) {
                if (!config_.average_when_others_act && t_ % config_.strategy_interval == 0) update_strategy(game_.root(), player);
                if (t_ > config_.prune_after && rng_.uniform() >= config_.explore_probability) {
                    traverse(game_.root(), player, true);
                } else {
                    traverse(game_.root(), player, false);
                }
            }
            if (config_.discount_interval > 0 && t_ < config_.discount_until &&
                t_ % config_.discount_interval == 0) {
                const double periods = static_cast<double>(t_ / config_.discount_interval);
                discount(periods / (periods + 1));
            }
        }
    }

    int64_t iterations() const { return t_; }
    size_t num_infosets() const { return infosets_.size(); }
    int64_t pruned_actions() const { return pruned_actions_; }
    const std::unordered_map<uint64_t, Infoset>& infosets() const { return infosets_; }
    const Infoset* find(uint64_t key) const {
        const auto it = infosets_.find(key);
        return it == infosets_.end() ? nullptr : &it->second;
    }

    // CALCULATE-STRATEGY: regret matching.
    static void calculate_strategy(const Infoset& infoset, int num_actions, double* sigma) {
        regret_matching(infoset.regret.data(), num_actions, sigma);
    }

    // The final strategy: phi normalized. Uniform where nothing was counted.
    void average_strategy(const State& state, int num_actions, double* sigma) const {
        const Infoset* infoset = find(game_.infoset_key(state));
        double sum = 0;
        for (int a = 0; infoset && a < num_actions; ++a) sum += infoset->average[a];
        for (int a = 0; a < num_actions; ++a) sigma[a] = sum > 0 ? infoset->average[a] / sum : 1.0 / num_actions;
    }

    void current_strategy(const State& state, int num_actions, double* sigma) const {
        const Infoset* infoset = find(game_.infoset_key(state));
        calculate_strategy(infoset ? *infoset : Infoset{}, num_actions, sigma);
    }

    // Strategies in the form src/cfr/exact.h evaluates.
    auto average_policy() const {
        return [this](const State& s, int n, double* sigma) { average_strategy(s, n, sigma); };
    }
    auto current_policy() const {
        return [this](const State& s, int n, double* sigma) { current_strategy(s, n, sigma); };
    }

private:
    int sample(const double* sigma, int num_actions) { return sample_action(sigma, num_actions, rng_.uniform()); }

    // Whether the betting is over at h. A game where cards may still be
    // dealt after the last action (an all-in before the river) says so itself.
    bool ends_hand(const State& h) const {
        if constexpr (requires { game_.betting_over(h); }) {
            return game_.betting_over(h);
        } else {
            return game_.is_terminal(h);
        }
    }

    State sample_chance(const State& h) {
        return game_.apply_chance(h, static_cast<int>(rng_.below(static_cast<uint32_t>(game_.num_chance_outcomes(h)))));
    }

    // UPDATE-STRATEGY.
    void update_strategy(const State& h, int player) {
        if (game_.is_terminal(h) || !game_.in_hand(h, player)) return;
        if (game_.is_chance(h)) return update_strategy(sample_chance(h), player);
        if (game_.betting_round(h) > config_.average_max_round) return;
        const int num_actions = game_.num_actions(h);
        if (game_.player_to_act(h) == player) {
            Infoset& infoset = infosets_[game_.infoset_key(h)];
            double sigma[kMaxActions];
            calculate_strategy(infoset, num_actions, sigma);
            const int a = sample(sigma, num_actions);
            infoset.average[a] += 1;
            update_strategy(game_.apply(h, a), player);
        } else {
            for (int a = 0; a < num_actions; ++a) update_strategy(game_.apply(h, a), player);
        }
    }

    // TRAVERSE-MCCFR and, with `prune` set, TRAVERSE-MCCFR-P. The two differ
    // only in whether very negative actions are skipped.
    double traverse(const State& h, int player, bool prune) {
        if (game_.is_terminal(h)) return game_.utility(h, player);
        // A game that knows what a player who is out of the hand ends up
        // with can say so, which saves playing the hand out.
        if constexpr (requires { game_.folded_utility(h, player); }) {
            if (!game_.in_hand(h, player)) return game_.folded_utility(h, player);
        }
        // The pseudocode tests "not in hand" before "chance node"; chance is
        // tested first here so that action 0 is only ever a player's action.
        if (game_.is_chance(h)) return traverse(sample_chance(h), player, prune);
        if (!game_.in_hand(h, player)) return traverse(game_.apply(h, 0), player, prune);

        const int num_actions = game_.num_actions(h);
        Infoset& infoset = infosets_[game_.infoset_key(h)];
        double sigma[kMaxActions];
        calculate_strategy(infoset, num_actions, sigma);

        if (game_.player_to_act(h) != player) {
            if (config_.average_when_others_act && game_.betting_round(h) <= config_.average_max_round) {
                for (int a = 0; a < num_actions; ++a) infoset.average[a] += sigma[a];
            }
            return traverse(game_.apply(h, sample(sigma, num_actions)), player, prune);
        }

        double value = 0;
        double action_value[kMaxActions];
        bool explored[kMaxActions];
        for (int a = 0; a < num_actions; ++a) {
            const State next = game_.apply(h, a);
            // Never pruned: the last betting round, and actions that end the hand.
            explored[a] = !prune || infoset.regret[a] > config_.prune_threshold || game_.is_last_round(h) ||
                          ends_hand(next);
            if (!explored[a]) {
                ++pruned_actions_;
                continue;
            }
            action_value[a] = traverse(next, player, prune);
            value += sigma[a] * action_value[a];
        }
        for (int a = 0; a < num_actions; ++a) {
            if (!explored[a]) continue;
            // Regrets are 4-byte integers with a floor.
            const int64_t updated = infoset.regret[a] + std::llround(action_value[a] - value);
            infoset.regret[a] = static_cast<int32_t>(std::clamp<int64_t>(
                updated, config_.regret_floor, std::numeric_limits<int32_t>::max()));
        }
        return value;
    }

    // Lines 20 to 26: linear CFR discounting of regrets and of the average.
    void discount(double d) {
        for (auto& [key, infoset] : infosets_) {
            for (int a = 0; a < kMaxActions; ++a) {
                infoset.regret[a] = static_cast<int32_t>(std::lround(infoset.regret[a] * d));
                infoset.average[a] *= d;
            }
        }
    }

    const Game& game_;
    MccfrConfig config_;
    Rng rng_;
    int64_t t_ = 0;
    int64_t pruned_actions_ = 0;
    std::unordered_map<uint64_t, Infoset> infosets_;
};

}  // namespace poker
