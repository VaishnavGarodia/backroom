// The fast solver against the frozen first version (reference_subgame.cpp).
// The two do the same arithmetic in a different order, so after the same
// number of iterations their answers agree to rounding. Rounding differences
// grow as iterations go on (a regret a hair above zero in one is a hair
// below in the other), so the strict comparison is made early, and a long
// run only has to end equally hard to exploit.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string_view>

#include "reference_subgame.h"
#include "search/subgame.h"
#include "test.h"

using namespace poker;

namespace {

const char* kMenu = "preflop 1+: allin\nflop 1+: allin\nturn 1: 1/2 1 allin\nturn 2+: allin\nriver 1: 1/3 1 allin\nriver 2: 3x allin\nriver 3+: allin\n";

std::vector<Card> board_cards(std::string_view text) {
    std::vector<Card> out;
    for (size_t i = 0; i + 1 < text.size(); i += 3) out.push_back(*parse_card(text.substr(i, 2)));
    return out;
}

struct Comparison {
    double strategy = 0;        // largest difference in any probability
    double exploitability = 0;  // difference in the two exploitability figures
    int nodes = 0;
    bool same_tree = true;
};

// Solves the same subgame with both solvers and compares every strategy of
// the first betting round, and how exploitable each whole solution is (which
// also depends on every later strategy).
Comparison compare(std::string_view board_text, const Range reach[2], int iterations, int threads, const std::vector<Action>& path) {
    const auto board = board_cards(board_text);
    const int street = board.size() == 5 ? 3 : 2;
    GameConfig config;
    config.num_players = 2;
    HandState root(config);
    root.apply(Action::raise(300));
    root.apply(Action::call());
    while (root.street() < street) root.apply(Action::call());
    const BetMenu menu = *BetMenu::parse(kMenu, nullptr);

    Subgame fast(root, board.data(), static_cast<int>(board.size()), menu, reach, threads, path);
    ReferenceSubgame slow(root, board.data(), static_cast<int>(board.size()), menu, reach, 1, path);
    fast.solve(iterations);
    slow.solve(iterations);

    Comparison out;
    out.same_tree = fast.num_nodes() == slow.num_nodes() && fast.path_node() == slow.path_node();
    if (!out.same_tree) return out;
    std::vector<int> todo = {0};
    std::vector<float> a, b;
    while (!todo.empty()) {
        const int node = todo.back();
        todo.pop_back();
        ++out.nodes;
        fast.strategy(node, a);
        slow.strategy(node, b);
        out.same_tree = out.same_tree && a.size() == b.size() && fast.actions(node).size() == slow.actions(node).size();
        if (!out.same_tree) return out;
        // Only hands the board allows; nothing reads the others.
        const size_t n = fast.actions(node).size();
        for (size_t i = 0; i < a.size(); ++i) {
            const auto& pair = hole_pairs()[i / n];
            if (std::find(board.begin(), board.end(), pair[0]) != board.end() || std::find(board.begin(), board.end(), pair[1]) != board.end()) continue;
            out.strategy = std::max(out.strategy, static_cast<double>(std::fabs(a[i] - b[i])));
        }
        for (size_t k = 0; k < fast.actions(node).size(); ++k) {
            const int child = fast.child_decision(node, static_cast<int>(k));
            if (child >= 0) todo.push_back(child);
        }
    }
    out.exploitability = std::fabs(fast.exploitability() - slow.exploitability());
    std::printf("    %d nodes, %d iterations, %d threads: strategies differ by at most %.6f, exploitability by %.6f\n", out.nodes, iterations, threads,
                out.strategy, out.exploitability);
    return out;
}

void uneven(Range reach[2]) {
    reach[0].fill(1.0f);
    reach[1].fill(1.0f);
    const auto& pairs = hole_pairs();
    for (int h = 0; h < kNumHoleCardPairs; ++h) {
        const size_t i = static_cast<size_t>(h);
        if (rank_of(pairs[i][0]) < 6 && rank_of(pairs[i][1]) < 6) reach[1][i] = 0.2f;
        if (rank_of(pairs[i][0]) == rank_of(pairs[i][1])) reach[0][i] = 0.05f * static_cast<float>(1 + h % 7);
    }
}

}  // namespace

// Early on the two must agree to rounding: a mistake in the arithmetic shows
// at once. Later a few single hands drift (see the top of the file), but the
// solutions as a whole stay equally hard to exploit.
TEST(fast_solver_matches_reference_on_the_river) {
    Range reach[2];
    uneven(reach);
    for (const int iterations : {1, 2, 3}) {
        const Comparison c = compare("Qs 9d 4c 4h Jd", reach, iterations, 1, {});
        CHECK(c.same_tree && c.nodes > 5);
        CHECK(c.strategy < 1e-4 && c.exploitability < 1e-4);
    }
    const Comparison later = compare("Qs 9d 4c 4h Jd", reach, 20, 1, {});
    CHECK(later.strategy < 0.01 && later.exploitability < 1e-4);
    const Comparison late = compare("Qs 9d 4c 4h Jd", reach, 200, 1, {});
    CHECK(late.exploitability < 1e-3);
}

TEST(fast_solver_matches_reference_on_the_river_after_a_real_bet) {
    Range reach[2];
    uneven(reach);
    // A bet no menu offers (270 into 600), then a raise. Amounts are totals for the hand.
    const std::vector<Action> path = {Action::raise(570), Action::raise(1200)};
    for (const int iterations : {1, 2, 3}) {
        const Comparison c = compare("Ks Kd 7c 2h 2d", reach, iterations, 1, path);
        CHECK(c.same_tree && c.nodes > 5);
        CHECK(c.strategy < 1e-4 && c.exploitability < 1e-4);
    }
    const Comparison later = compare("Ks Kd 7c 2h 2d", reach, 20, 1, path);
    CHECK(later.strategy < 0.01 && later.exploitability < 1e-4);
}

TEST(fast_solver_matches_reference_on_the_turn) {
    Range reach[2];
    uneven(reach);
    for (const int iterations : {1, 2}) {
        const Comparison c = compare("Qs 9d 4c Jd", reach, iterations, 1, {});
        CHECK(c.same_tree && c.nodes > 3);
        CHECK(c.strategy < 1e-4 && c.exploitability < 1e-4);
    }
    // More threads must not change the answer.
    const std::vector<Action> path = {Action::call(), Action::raise(710)};
    for (const int iterations : {2, 12}) {
        const Comparison c = compare("Qs 9d 4c Jd", reach, iterations, 4, path);
        CHECK(c.same_tree && c.nodes > 3);
        CHECK(c.strategy < (iterations == 2 ? 1e-4 : 0.01) && c.exploitability < 1e-3);
    }
}

TEST(turn_solver_without_river_averages_gives_the_same_turn_strategy) {
    Range reach[2];
    uneven(reach);
    const auto board = board_cards("Qs 9d 4c Jd");
    GameConfig config;
    config.num_players = 2;
    HandState root(config);
    root.apply(Action::raise(300));
    root.apply(Action::call());
    while (root.street() < 2) root.apply(Action::call());
    const BetMenu menu = *BetMenu::parse(kMenu, nullptr);
    Subgame with(root, board.data(), 4, menu, reach, 2);
    Subgame without(root, board.data(), 4, menu, reach, 2, {}, false);
    with.solve(10);
    without.solve(10);
    std::vector<float> a, b;
    with.strategy(0, a);
    without.strategy(0, b);
    // The same arithmetic in the same order: exactly equal.
    CHECK(a == b);
}
