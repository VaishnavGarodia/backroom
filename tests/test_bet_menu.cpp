#include <string>
#include <vector>

#include "abstraction/bet_menu.h"
#include "abstraction/tree_size.h"
#include "test.h"

using namespace poker;

namespace {

BetMenu menu_from(const std::string& text) {
    std::string error;
    const auto menu = BetMenu::parse(text, &error);
    if (!menu) std::printf("    menu error: %s\n", error.c_str());
    return *menu;
}

const char* kSimple = "preflop 1: 0.4 0.5 0.6 1\npreflop 2+: 1 allin\nflop 1: 0.5 1 allin\nflop 2+: 1 allin\n"
                      "turn 1: 0.5 1 allin\nturn 2+: 1 allin\nriver 1: 0.5 1 allin\nriver 2+: 1 allin\n";
const char* kAllInOnly = "preflop 1+: allin\nflop 1+: allin\nturn 1+: allin\nriver 1+: allin\n";

std::vector<int> raise_sizes(const BetMenu& menu, const HandState& state) {
    std::vector<Action> actions;
    menu.actions(state, actions);
    std::vector<int> out;
    for (const Action a : actions) {
        if (a.type == ActionType::Raise) out.push_back(a.raise_to);
    }
    return out;
}

}  // namespace

TEST(menu_rejects_bad_files) {
    std::string error;
    CHECK(!BetMenu::parse("preflop 1: 0.5\n", &error) && error.find("flop") != std::string::npos);
    CHECK(!BetMenu::parse("showdown 1: 0.5\n", &error));
    CHECK(!BetMenu::parse("preflop 2: 0.5\n", &error));
    CHECK(!BetMenu::parse("preflop 1: half\n", &error));
    CHECK(BetMenu::parse(std::string(kSimple) + "# a comment\n\n", &error).has_value());
    CHECK(!BetMenu::load("menus/missing.menu", &error));
}

TEST(menu_opening_sizes_match_the_published_hands) {
    // First to act before the flop: the pot after calling is 250, so 0.4,
    // 0.5 and 0.6 pot are raises to 200, 225 and 250, the three opening
    // sizes Pluribus used most.
    const BetMenu menu = menu_from(kSimple);
    const HandState state{GameConfig{}};
    CHECK((raise_sizes(menu, state) == std::vector<int>{200, 225, 250, 350}));
    std::vector<Action> actions;
    menu.actions(state, actions);
    CHECK(actions.size() == 6 && actions[0].type == ActionType::Fold && actions[1].type == ActionType::Call);
}

TEST(menu_uses_the_row_for_the_raise_number) {
    const BetMenu menu = menu_from(kSimple);
    HandState state{GameConfig{}};
    state.apply(Action::raise(225));
    CHECK(state.raises_this_street() == 1);
    // Second raise: pot 375 plus a call of 225 is 600, so a pot raise is to 825; or all-in.
    CHECK((raise_sizes(menu, state) == std::vector<int>{825, 10000}));
    for (int i = 0; i < 4; ++i) state.apply(Action::fold());
    state.apply(Action::call());  // big blind calls; the flop starts
    CHECK(state.street() == 1 && state.raises_this_street() == 0);
    // No fold when there is nothing to call; pot is 500.
    std::vector<Action> actions;
    menu.actions(state, actions);
    CHECK(actions[0].type == ActionType::Call);
    CHECK((raise_sizes(menu, state) == std::vector<int>{475, 725, 10000}));
}

TEST(menu_clamps_to_the_minimum_raise_and_to_all_in) {
    const BetMenu tiny = menu_from("preflop 1+: 0.01 0.02 50\nflop 1+: 1\nturn 1+: 1\nriver 1+: 1\n");
    // Two sizes below the minimum raise become one minimum raise; fifty times the pot is all-in.
    CHECK((raise_sizes(tiny, HandState{GameConfig{}}) == std::vector<int>{200, 10000}));
    // A short stack that cannot make a full raise may still go all-in.
    GameConfig game;
    game.num_players = 3;
    const HandState shorty(game, {10000, 10000, 150});
    CHECK((raise_sizes(menu_from(kSimple), shorty) == std::vector<int>{150}));
}

TEST(menu_offers_no_raise_nobody_can_call) {
    GameConfig game;
    game.num_players = 2;
    HandState state(game, {10000, 300});
    state.apply(Action::call());
    state.apply(Action::raise(300));  // the short stack is all-in
    CHECK(raise_sizes(menu_from(kSimple), state).empty());
}

TEST(menu_offers_no_raise_when_a_short_all_in_did_not_reopen_betting) {
    HandState state(GameConfig{5, 10000, 50, 100}, {10000, 10000, 10000, 150, 10000});
    state.apply(Action::call());
    state.apply(Action::raise(150));
    state.apply(Action::fold());
    state.apply(Action::fold());
    state.apply(Action::call());
    const auto menu = menu_from(kSimple);
    CHECK(raise_sizes(menu, state).empty());
    std::vector<Action> actions;
    menu.actions(state, actions);
    CHECK(actions.size() == 2);
    for (const auto action : actions) CHECK(state.is_legal(action));
}

TEST(menu_offers_a_raise_after_cumulative_short_all_ins_reopen_betting) {
    HandState state(GameConfig{5, 10000, 50, 100}, {10000, 10000, 10000, 150, 200});
    state.apply(Action::call());
    state.apply(Action::raise(150));
    state.apply(Action::raise(200));
    state.apply(Action::call());
    state.apply(Action::call());
    const auto menu = menu_from(kSimple);
    CHECK(!raise_sizes(menu, state).empty());
    std::vector<Action> actions;
    menu.actions(state, actions);
    for (const auto action : actions) CHECK(state.is_legal(action));
}

TEST(menu_offers_no_action_at_a_terminal_short_blind_showdown) {
    const HandState state(GameConfig{2, 10000, 50, 100}, {10000, 25});
    std::vector<Action> actions;
    menu_from(kSimple).actions(state, actions);
    CHECK(actions.empty());
}

TEST(tree_count_matches_a_hand_count) {
    // Heads-up, 200 chips each, all-in the only raise. Counted by hand:
    // before the flop 4 decisions with 9 actions and 5 ways to end; on each
    // later round 4 decisions with 8 actions and 4 ways to end, plus the
    // check-check showdown on the river.
    GameConfig game;
    game.num_players = 2;
    game.starting_stack = 200;
    const TreeSize size = count_tree(game, menu_from(kAllInOnly));
    CHECK((size.decisions == std::array<uint64_t, 4>{4, 4, 4, 4}));
    CHECK((size.actions == std::array<uint64_t, 4>{9, 8, 8, 8}));
    CHECK((size.terminals == std::array<uint64_t, 4>{5, 4, 4, 5}));
    CHECK(size.total_sequences() == 34);
}

TEST(tree_count_matches_the_walk_of_every_history) {
    const BetMenu menu = menu_from(kSimple);
    for (const auto& [players, stack] : {std::pair{2, 2000}, std::pair{3, 1000}, std::pair{4, 500}}) {
        GameConfig game;
        game.num_players = players;
        game.starting_stack = stack;
        const TreeSize fast = count_tree(game, menu), slow = count_tree_slowly(game, menu);
        CHECK(fast.decisions == slow.decisions && fast.actions == slow.actions && fast.terminals == slow.terminals);
        CHECK(fast.total_sequences() > 1000);
        // Every sequence but the empty one ends in exactly one action.
        CHECK(fast.total_sequences() == 1 + fast.actions[0] + fast.actions[1] + fast.actions[2] + fast.actions[3]);
    }
}

TEST(menu_wager_multiples_and_raise_caps) {
    // Raises as multiples of the wager being faced, a fraction written as
    // 2/3, a row that covers a range of raises, and a cap on raises.
    const BetMenu menu = menu_from("preflop 1+: 2x 3x 4x allin\npreflop 3+:\nflop 1: 1/3 2/3 1\nflop 2+: 3x\n"
                                   "turn 1+: 1\nriver 1+: 1\n");
    HandState state{GameConfig{}};
    // The big blind is the first wager: open to 2, 3 or 4 big blinds.
    CHECK((raise_sizes(menu, state) == std::vector<int>{200, 300, 400, 10000}));
    state.apply(Action::raise(300));
    CHECK(state.wager() == 300);
    CHECK((raise_sizes(menu, state) == std::vector<int>{600, 900, 1200, 10000}));
    state.apply(Action::raise(900));
    CHECK(raise_sizes(menu, state).empty());  // capped at two raises
    for (int i = 0; i < 4; ++i) state.apply(Action::fold());
    state.apply(Action::call());
    // Flop: pot 1,950. No wager yet, so only the pot fractions apply.
    CHECK(state.street() == 1 && state.wager() == 0);
    CHECK((raise_sizes(menu, state) == std::vector<int>{1550, 2200, 2850}));
    state.apply(Action::raise(1550));  // a bet of 650
    CHECK(state.wager() == 650);
    CHECK((raise_sizes(menu, state) == std::vector<int>{900 + 3 * 650}));

    std::string error;
    CHECK(!BetMenu::parse("preflop 1: 1x\n", &error));
    CHECK(!BetMenu::parse("preflop 1: 1/0\n", &error));
}
