#include "blueprint/match.h"

#include <array>
#include <cmath>
#include <vector>

#include "abstraction/parallel.h"
#include "cfr/regret_matching.h"

namespace poker {

void BlueprintPolicy::strategy(const DecisionNode* node, int bucket, double* sigma) const {
    // The average strategy wherever the run kept one: the game's first round
    // in the paper's setup, every round when averaging as others act. The
    // rounds without one are in the snapshots.
    if (node->average && trainer->average_strategy(node, bucket, sigma)) return;
    if (!node->average && snapshots && snapshots->strategy(node, bucket, sigma)) return;
    trainer->current_strategy(node, bucket, sigma);
}

MatchResult play_match(const BlueprintPolicy& first, const BlueprintPolicy& second, int64_t deals, uint64_t seed, int threads) {
    const BlueprintTrainer& setup = *first.trainer;
    const int n = setup.num_players();
    const uint32_t seatings = (1u << n) - 2;  // masks 1 .. 2^n - 2: bit set = `first` sits there

    struct Sum {
        double total = 0, squares = 0;
    };
    std::vector<Sum> sums(static_cast<size_t>(threads));
    parallel_for(static_cast<size_t>(deals), threads, 64, [&](size_t begin, size_t end, int thread) {
        std::vector<Action> actions;
        for (size_t deal = begin; deal < end; ++deal) {
            Rng dealer(seed, deal * 2);
            std::array<std::array<Card, 2>, kMaxSeats> hole{};
            std::array<Card, 5> board{};
            uint64_t used = 0;
            auto draw = [&] {
                for (;;) {
                    const auto c = static_cast<Card>(dealer.below(kNumCards));
                    if (used >> c & 1) continue;
                    used |= 1ull << c;
                    return c;
                }
            };
            for (int p = 0; p < n; ++p) hole[static_cast<size_t>(p)] = {draw(), draw()};
            for (Card& c : board) c = draw();

            double advantage = 0;
            for (uint32_t seating = 1; seating <= seatings; ++seating) {
                Rng rng(seed, deal * 2 + 1);  // the same choices-in-waiting for every seating
                HandState state(setup.game());
                const Node* node[2] = {first.trainer->root(), second.trainer->root()};
                while (!state.is_terminal()) {
                    const int seat = state.player_to_act();
                    const int who = seating >> seat & 1 ? 0 : 1;
                    const BlueprintPolicy& policy = who == 0 ? first : second;
                    setup.menu().actions(state, actions);
                    const int count = static_cast<int>(actions.size());
                    double sigma[16];
                    if (node[who]) {
                        const int bucket = setup.buckets().bucket(state.street(), hole[static_cast<size_t>(seat)].data(), board.data());
                        policy.strategy(BlueprintTrainer::as_decision(node[who]), bucket, sigma);
                    } else {
                        for (int a = 0; a < count; ++a) sigma[a] = 1.0 / count;
                    }
                    const int a = sample_action(sigma, count, rng.uniform());
                    state.apply(actions[static_cast<size_t>(a)]);
                    for (const Node*& current : node) {
                        if (current) current = BlueprintTrainer::child(BlueprintTrainer::as_decision(current), a);
                    }
                }
                const auto payoffs = state.payoffs({hole.data(), static_cast<size_t>(n)}, board);
                double won = 0;
                int seats = 0;
                for (int p = 0; p < n; ++p) {
                    if (seating >> p & 1) won += payoffs[static_cast<size_t>(p)], ++seats;
                }
                advantage += won / seats;
            }
            advantage /= seatings;
            sums[static_cast<size_t>(thread)].total += advantage;
            sums[static_cast<size_t>(thread)].squares += advantage * advantage;
        }
    });
    double total = 0, squares = 0;
    for (const Sum& s : sums) total += s.total, squares += s.squares;
    const double mean = total / static_cast<double>(deals);
    const double variance = std::max(0.0, squares / static_cast<double>(deals) - mean * mean);
    const double to_mbb = 1000.0 / setup.game().big_blind;
    MatchResult result;
    result.mbb_per_hand = mean * to_mbb;
    result.standard_error = std::sqrt(variance / static_cast<double>(deals)) * to_mbb;
    result.deals = deals;
    result.hands = deals * seatings;
    return result;
}

}  // namespace poker
