#include <cmath>

#include "cfr/exact.h"
#include "games/kuhn.h"
#include "games/leduc.h"
#include "test.h"

using namespace poker;

namespace {

const auto uniform = [](const auto&, int n, double* probs) {
    for (int a = 0; a < n; ++a) probs[a] = 1.0 / n;
};

bool near(double a, double b, double tolerance = 1e-9) { return std::fabs(a - b) < tolerance; }

template <class Game>
long count_infosets(const Game& game) {
    std::unordered_map<uint64_t, int> seen;
    auto walk = [&](auto&& self, const typename Game::State& s) -> void {
        if (game.is_terminal(s)) return;
        if (game.is_chance(s)) {
            for (int k = 0; k < game.num_chance_outcomes(s); ++k) self(self, game.apply_chance(s, k));
            return;
        }
        // The same key must always mean the same player and action count.
        const int tag = game.player_to_act(s) * 16 + game.num_actions(s);
        const auto [it, fresh] = seen.emplace(game.infoset_key(s), tag);
        CHECK(it->second == tag);
        for (int a = 0; a < game.num_actions(s); ++a) self(self, game.apply(s, a));
    };
    walk(walk, game.root());
    return static_cast<long>(seen.size());
}

}  // namespace

TEST(kuhn_payoffs) {
    const Kuhn game{2, 1};
    auto deal = [&](int a, int b) { return game.apply_chance(game.apply_chance(game.root(), a), b > a ? b - 1 : b); };
    // King against jack: check-check wins the ante, bet-call wins two.
    auto s = game.apply(game.apply(deal(2, 0), 0), 0);
    CHECK(game.is_terminal(s) && game.utility(s, 0) == 1 && game.utility(s, 1) == -1);
    s = game.apply(game.apply(deal(2, 0), 1), 1);
    CHECK(game.is_terminal(s) && game.utility(s, 0) == 2 && game.utility(s, 1) == -2);
    // Jack bets and the king folds: the bettor wins the ante.
    s = game.apply(game.apply(deal(0, 2), 1), 0);
    CHECK(game.is_terminal(s) && game.utility(s, 0) == 1 && !game.in_hand(s, 1));
    // Check, bet, call.
    s = game.apply(game.apply(deal(0, 2), 0), 1);
    CHECK(!game.is_terminal(s) && game.player_to_act(s) == 0);
    s = game.apply(s, 1);
    CHECK(game.is_terminal(s) && game.utility(s, 0) == -2 && game.utility(s, 1) == 2);
}

TEST(leduc_payoffs) {
    const Leduc game{2, 1};
    auto deal = [&](int a, int b) { return game.apply_chance(game.apply_chance(game.root(), a), b > a ? b - 1 : b); };
    // Nothing to call at the start, so fold is not offered.
    auto s = deal(0, 5);
    CHECK(game.num_actions(s) == 2 && game.move_for(s, 0) == Leduc::kCall);
    // Raise, re-raise: the cap of two raises removes the raise option.
    s = game.apply(game.apply(s, 1), 2);
    CHECK(game.num_actions(s) == 2 && game.move_for(s, 0) == Leduc::kFold);
    // Call, then a public card that pairs player 0's jack beats a king.
    s = game.apply(s, 1);
    CHECK(game.is_chance(s) && game.num_chance_outcomes(s) == 4);
    s = game.apply_chance(s, 0);  // card 1, the other jack
    CHECK(s.board == 1 && game.player_to_act(s) == 0);
    s = game.apply(game.apply(s, 1), 1);  // player 0 bets 4, player 1 calls
    CHECK(game.is_terminal(s) && game.utility(s, 0) == 9 && game.utility(s, 1) == -9);
    // Equal ranks split the pot.
    s = game.apply_chance(game.apply(game.apply(deal(2, 3), 0), 0), 0);
    s = game.apply(game.apply(s, 0), 0);
    CHECK(game.is_terminal(s) && game.utility(s, 0) == 0 && game.utility(s, 1) == 0);
}

TEST(toy_games_have_the_known_number_of_decision_points) {
    CHECK(count_infosets(Kuhn{2, 1}) == 12);
    CHECK(count_infosets(Kuhn{3, 1}) == 48);
    CHECK(count_infosets(Leduc{2, 1}) == 936);
}

// Reference numbers produced by OpenSpiel for the uniform-random strategy
// (scripts/openspiel_reference.py). Matching them checks the game rules and
// the best-response calculation at the same time.
TEST(uniform_strategy_matches_openspiel_kuhn) {
    const Kuhn two{2, 1}, three{3, 1};
    CHECK(near(nash_conv(two, uniform), 0.9166666666666665));
    CHECK(near(expected_values(two, uniform)[0], 0.125));
    CHECK(near(nash_conv(three, uniform), 2.0624999999999996));
    const auto values = expected_values(three, uniform);
    CHECK(near(values[0], 0.234375) && near(values[1], -0.046875) && near(values[2], -0.1875));
}

TEST(uniform_strategy_matches_openspiel_leduc) {
    const Leduc two{2, 1}, three{3, 1};
    CHECK(near(nash_conv(two, uniform), 4.747222222222222));
    CHECK(near(expected_values(two, uniform)[0], -0.07812500000000012));
    CHECK(near(nash_conv(three, uniform), 12.611221340388006));
    const auto values = expected_values(three, uniform);
    CHECK(near(values[0], -0.1586130401234569) && near(values[1], -0.019097222222222432) &&
          near(values[2], 0.17771026234567885));
}

TEST(payoff_scale_only_rescales_values) {
    CHECK(near(nash_conv(Leduc{2, 100}, uniform), 474.7222222222222, 1e-7));
    CHECK(near(exploitability(Leduc{2, 100}, uniform), 4.747222222222222 / 2));
}
