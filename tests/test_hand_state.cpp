#include <array>
#include <cmath>
#include <string_view>
#include <vector>

#include "game/hand_state.h"
#include "test.h"

using namespace poker;

namespace {

std::vector<std::array<Card, 2>> holes(std::initializer_list<std::string_view> hands) {
    std::vector<std::array<Card, 2>> out;
    for (auto h : hands) out.push_back({*parse_card(h.substr(0, 2)), *parse_card(h.substr(2, 2))});
    return out;
}

std::vector<Card> cards(std::string_view text) {
    std::vector<Card> out;
    for (size_t i = 0; i + 1 < text.size(); i += 2) out.push_back(*parse_card(text.substr(i, 2)));
    return out;
}

bool near(double a, double b) { return std::fabs(a - b) < 1e-9; }

}  // namespace

TEST(state_blinds_and_first_to_act_six_players) {
    HandState s{GameConfig{}};
    CHECK(s.committed(0) == 50 && s.committed(1) == 100);
    CHECK(s.pot() == 150);
    CHECK(s.street() == 0 && s.player_to_act() == 2);
    CHECK(s.call_amount() == 100);
    CHECK(s.min_raise_to() == 200 && s.max_raise_to() == 10000);
}

TEST(state_everyone_folds_to_the_big_blind) {
    HandState s{GameConfig{}};
    for (int i = 0; i < 5; ++i) s.apply(Action::fold());
    CHECK(s.is_terminal() && !s.is_showdown());
    const auto p = s.payoffs({}, {});
    CHECK(near(p[0], -50) && near(p[1], 50) && near(p[2], 0));
}

TEST(state_big_blind_gets_an_option_after_limps) {
    HandState s{GameConfig{}};
    for (int i = 0; i < 4; ++i) s.apply(Action::call());  // seats 2..5 limp
    s.apply(Action::call());                              // small blind completes
    CHECK(s.street() == 0 && s.player_to_act() == 1);     // big blind still to act
    CHECK(!s.is_legal(Action::fold()));                   // nothing to call
    s.apply(Action::call());                              // checks
    CHECK(s.street() == 1 && s.player_to_act() == 0);     // flop, small blind first
    CHECK(s.pot() == 600);
}

TEST(state_minimum_raise_rules) {
    HandState s{GameConfig{}};
    CHECK(!s.is_legal(Action::raise(150)));  // below the 200 minimum
    CHECK(s.is_legal(Action::raise(200)));
    s.apply(Action::raise(300));             // a raise of 200 over the blind
    CHECK(s.min_raise_to() == 500);          // next raise must be at least 200 more
    CHECK(!s.is_legal(Action::raise(450)));
    CHECK(s.is_legal(Action::raise(500)));
    CHECK(!s.is_legal(Action::raise(10001)));
    CHECK(s.is_legal(Action::raise(10000)));
}

TEST(state_minimum_raise_resets_each_round) {
    HandState s{GameConfig{}};
    s.apply(Action::raise(1000));
    for (int i = 0; i < 3; ++i) s.apply(Action::fold());
    s.apply(Action::fold());   // small blind
    s.apply(Action::call());   // big blind calls, flop
    CHECK(s.street() == 1 && s.player_to_act() == 1);
    CHECK(s.bet_to() == 1000 && s.min_raise_to() == 1100);
    CHECK(s.call_amount() == 0);
}

TEST(state_raise_reopens_the_betting) {
    HandState s{GameConfig{}};
    s.apply(Action::call());        // seat 2 limps
    s.apply(Action::raise(400));    // seat 3 raises
    s.apply(Action::fold());
    s.apply(Action::fold());
    s.apply(Action::fold());        // small blind
    s.apply(Action::fold());        // big blind
    CHECK(!s.is_terminal() && s.player_to_act() == 2);  // the limper must act again
    s.apply(Action::call());
    CHECK(s.street() == 1);
}

TEST(state_all_in_and_call_skips_to_showdown) {
    HandState s{GameConfig{}};
    s.apply(Action::raise(10000));
    for (int i = 0; i < 3; ++i) s.apply(Action::fold());
    s.apply(Action::fold());  // small blind
    s.apply(Action::call());  // big blind calls all-in
    CHECK(s.is_terminal() && s.is_showdown() && s.street() == 3);

    const auto h = holes({"2c3d", "AsAh", "KsKh", "4c5d", "6c7d", "8c9d"});
    const auto p = s.payoffs(h, cards("2h7s9dJcQc"));
    CHECK(near(p[0], -50) && near(p[1], 10050) && near(p[2], -10000));
}

TEST(state_split_pot_divides_evenly) {
    HandState s{GameConfig{}};
    s.apply(Action::call());
    for (int i = 0; i < 3; ++i) s.apply(Action::fold());
    s.apply(Action::fold());  // small blind folds its 50
    s.apply(Action::call());  // big blind checks
    for (int street = 1; street <= 3; ++street) {
        s.apply(Action::call());
        s.apply(Action::call());
    }
    CHECK(s.is_showdown());
    // Both play the board's straight: the 250 pot splits, 125 each.
    const auto h = holes({"2c3d", "2h3s", "2d3c", "4c5d", "6c7d", "8c9d"});
    const auto p = s.payoffs(h, cards("TsJdQhKcAd"));
    CHECK(near(p[0], -50) && near(p[1], 25) && near(p[2], 25));
}

TEST(state_side_pots_with_uneven_stacks) {
    GameConfig config;
    config.num_players = 3;
    // Seat 0 (small blind) is short with 300; seats 1 and 2 have 1000.
    HandState s(config, {300, 1000, 1000});
    s.apply(Action::raise(1000));  // seat 2 all-in
    s.apply(Action::call());       // seat 0 calls all-in for 300
    CHECK(s.committed(0) == 300);
    s.apply(Action::call());       // seat 1 calls 1000
    CHECK(s.is_showdown());

    // Seat 0 has the best hand, seat 1 the second best.
    const auto h = holes({"AsAh", "KsKh", "QsQh"});
    const auto p = s.payoffs(h, cards("2c7d9hJc3s"));
    CHECK(near(p[0], 600));    // main pot 900 minus the 300 put in
    CHECK(near(p[1], 400));    // side pot 1400 minus the 1000 put in
    CHECK(near(p[2], -1000));
    CHECK(near(p[0] + p[1] + p[2], 0));
}

TEST(state_heads_up_blinds_and_order) {
    GameConfig config;
    config.num_players = 2;
    HandState s(config);
    CHECK(s.player_to_act() == 0);  // small blind (button) first before the flop
    s.apply(Action::call());
    CHECK(s.player_to_act() == 1);
    s.apply(Action::call());
    CHECK(s.street() == 1 && s.player_to_act() == 1);  // big blind first after it
}

TEST(state_short_all_in_does_not_reopen_a_prior_caller) {
    GameConfig game{5, 10000, 50, 100};
    HandState s(game, {10000, 10000, 10000, 150, 10000});
    s.apply(Action::call());        // UTG has acted at 100.
    s.apply(Action::raise(150));    // A legal, incomplete all-in raise.
    s.apply(Action::fold());
    s.apply(Action::fold());
    CHECK(s.player_to_act() == 1);
    CHECK(s.raise_is_reopened() && s.is_legal(Action::raise(250)));  // BB has not acted.
    s.apply(Action::call());
    CHECK(s.player_to_act() == 2 && s.call_amount() == 50);
    CHECK(!s.raise_is_reopened() && !s.can_raise());
    CHECK(s.is_legal(Action::fold()) && s.is_legal(Action::call()));
    CHECK(!s.is_legal(Action::raise(250)) && !s.is_legal(Action::raise(525)));
    CHECK(!s.is_legal(Action::raise(10000)));  // All-in does not bypass reopening.
    s.apply(Action::call());
    CHECK(s.street() == 1 && s.player_to_act() == 1);
    CHECK(s.can_raise());  // A new street restores each player's betting rights.
}

TEST(state_cumulative_short_all_ins_reopen_separately_for_each_player) {
    GameConfig game{6, 10000, 50, 100};
    HandState s(game, {10000, 10000, 10000, 150, 10000, 200});
    s.apply(Action::call());         // Seat 2 acts at 100.
    s.apply(Action::raise(150));
    s.apply(Action::call());         // Seat 4 acts at 150.
    s.apply(Action::raise(200));      // Two short raises now total a full 100.
    s.apply(Action::call());
    s.apply(Action::call());
    CHECK(s.player_to_act() == 2 && s.min_raise_to() == 300);
    CHECK(s.can_raise() && s.is_legal(Action::raise(300)));
    s.apply(Action::call());
    CHECK(s.player_to_act() == 4 && s.call_amount() == 50);
    CHECK(!s.can_raise() && !s.is_legal(Action::raise(300)));
}

TEST(state_cumulative_short_all_ins_below_the_full_increment_stay_closed) {
    GameConfig game{5, 10000, 50, 100};
    HandState s(game, {10000, 10000, 10000, 150, 199});
    s.apply(Action::call());
    s.apply(Action::raise(150));
    s.apply(Action::raise(199));
    s.apply(Action::call());
    s.apply(Action::call());
    CHECK(s.player_to_act() == 2 && s.call_amount() == 99);
    CHECK(s.min_raise_to() == 299 && !s.can_raise());
}

TEST(state_short_all_ins_do_not_reduce_the_last_full_raise_increment) {
    GameConfig game{5, 10000, 50, 100};
    HandState s(game, {10000, 10000, 10000, 350, 500});
    s.apply(Action::raise(300));      // Full increment is 200.
    s.apply(Action::raise(350));
    s.apply(Action::raise(500));      // Another short increment of 150.
    s.apply(Action::call());
    s.apply(Action::call());
    CHECK(s.player_to_act() == 2 && s.min_raise_to() == 700);
    CHECK(s.can_raise() && !s.is_legal(Action::raise(600)));
    CHECK(s.is_legal(Action::raise(700)));
}

TEST(state_a_full_raise_reopens_even_when_followed_by_a_short_all_in) {
    GameConfig game{5, 10000, 50, 100};
    HandState s(game, {10000, 10000, 10000, 10000, 350});
    s.apply(Action::call());
    s.apply(Action::raise(300));
    s.apply(Action::raise(350));
    s.apply(Action::call());
    s.apply(Action::call());
    CHECK(s.player_to_act() == 2 && s.is_legal(Action::raise(550)));
    s.apply(Action::call());
    CHECK(s.player_to_act() == 3 && !s.can_raise());  // Raiser only faces 50 more.
}

TEST(state_a_check_is_an_action_for_short_opening_bet_reopening) {
    GameConfig game{3, 10000, 50, 100};
    HandState s(game, {10000, 150, 10000});
    for (int i = 0; i < 3; ++i) s.apply(Action::call());
    CHECK(s.street() == 1 && s.player_to_act() == 0);
    s.apply(Action::call());         // Checks at the street's opening price.
    s.apply(Action::raise(150));     // Only a 50-chip opening all-in bet.
    CHECK(s.player_to_act() == 2 && s.is_legal(Action::raise(250)));  // Unacted player.
    s.apply(Action::call());
    CHECK(s.player_to_act() == 0 && !s.can_raise());
    CHECK(!s.is_legal(Action::raise(250)));
}

TEST(state_a_check_can_raise_after_a_full_opening_bet) {
    HandState s(GameConfig{3, 10000, 50, 100});
    for (int i = 0; i < 3; ++i) s.apply(Action::call());
    s.apply(Action::call());
    s.apply(Action::raise(200));     // 100-chip flop bet, on top of 100 preflop.
    s.apply(Action::call());
    CHECK(s.player_to_act() == 0 && s.can_raise());
    CHECK(s.is_legal(Action::raise(300)));
}

TEST(state_no_raise_into_a_dry_side_pot) {
    HandState s(GameConfig{2, 10000, 50, 100}, {10000, 300});
    s.apply(Action::call());
    s.apply(Action::raise(300));
    CHECK(s.raise_is_reopened());
    CHECK(!s.raise_can_be_called() && !s.can_raise());
    CHECK(!s.is_legal(Action::raise(500)) && !s.is_legal(Action::raise(10000)));
}

TEST(state_heads_up_short_blinds_only_require_actual_unmatched_chips) {
    const GameConfig game{2, 10000, 50, 100};
    HandState s(game, {10000, 75});
    CHECK(!s.is_terminal() && s.player_to_act() == 0);
    CHECK(s.bet_to() == 75 && s.call_amount() == 25);
    CHECK(!s.can_raise() && !s.is_legal(Action::raise(175)));
    s.apply(Action::call());
    CHECK(s.is_showdown() && s.pot() == 150);

    const auto h = holes({"KsKh", "AsAh"});
    const auto board = cards("2c7d9hJc3s");
    for (const auto& stacks : {std::vector<int>{10000, 25}, std::vector<int>{25, 10000}}) {
        const HandState blinds(game, stacks);
        CHECK(blinds.is_showdown());  // No meaningless check against an all-in blind.
        const auto p = blinds.payoffs(h, board);
        CHECK(near(p[0], -25) && near(p[1], 25));  // Excess blind chips are refunded.
    }

    const HandState multiway(GameConfig{3, 10000, 50, 100}, {10000, 75, 10000});
    CHECK(multiway.bet_to() == 100 && multiway.call_amount() == 100);
}

TEST(bomb_pot_starts_on_the_flop_with_the_antes_in) {
    GameConfig game;
    game.num_players = 5;
    game.bomb_ante = 1000;
    HandState s{game};
    CHECK(s.street() == 1 && !s.is_terminal());
    CHECK(s.pot() == 5000 && s.players_in_hand() == 5);
    for (int seat = 0; seat < 5; ++seat) CHECK(s.committed(seat) == 1000 && s.chips_behind(seat) == 9000);
    // Seat 0 first, nothing to call, nobody may fold a free check, the
    // smallest bet is a big blind.
    CHECK(s.player_to_act() == 0 && s.call_amount() == 0 && s.wager() == 0);
    CHECK(!s.is_legal(Action::fold()));
    CHECK(s.min_raise_to() == 1100 && s.max_raise_to() == 10000);
    // Checked round: on to the turn, seat 0 first again.
    for (int seat = 0; seat < 5; ++seat) {
        CHECK(s.player_to_act() == seat);
        s.apply(Action::call());
    }
    CHECK(s.street() == 2 && s.player_to_act() == 0 && s.pot() == 5000);
}

TEST(bomb_pot_betting_and_payoffs) {
    GameConfig game;
    game.num_players = 3;
    game.bomb_ante = 1000;
    HandState s{game};
    s.apply(Action::raise(3500));  // seat 0 bets 2500 into 3000
    CHECK(s.player_to_act() == 1 && s.call_amount() == 2500 && s.min_raise_to() == 6000);
    s.apply(Action::fold());
    s.apply(Action::raise(10000));  // seat 2 all-in
    s.apply(Action::call());
    CHECK(s.is_terminal() && s.is_showdown() && s.pot() == 21000);
    const auto hole = holes({"AsAh", "7c2d", "KsKh"});
    const auto pay = s.payoffs(hole, cards("Qd9c4s3h8d"));
    CHECK(near(pay[0], 11000) && near(pay[1], -1000) && near(pay[2], -10000));
    CHECK(near(pay[0] + pay[1] + pay[2], 0));
}

TEST(bomb_pot_two_players_and_short_stacks) {
    GameConfig game;
    game.num_players = 2;
    game.bomb_ante = 1000;
    // Two players: seat 1 acts first after the flop, as in any hand.
    HandState two{game};
    CHECK(two.street() == 1 && two.player_to_act() == 1 && two.pot() == 2000);
    // A stack shorter than the ante is all-in for what it has; the others play on.
    game.num_players = 3;
    HandState shorty{game, {600, 10000, 10000}};
    CHECK(shorty.committed(0) == 600 && shorty.chips_behind(0) == 0 && shorty.pot() == 2600);
    CHECK(!shorty.is_terminal() && shorty.player_to_act() == 1);
    // With only one player left holding chips there is nothing to bet: straight to a showdown.
    HandState done{game, {600, 900, 10000}};
    CHECK(done.is_terminal() && done.is_showdown() && done.committed(2) == 1000);
    const auto pay = done.payoffs(holes({"AsAh", "KsKh", "7c2d"}), cards("Qd9c4s3h8d"));
    // Seat 0 wins 600 from each; seat 1 wins the next 300 from seat 2; seat 2 keeps its last 100.
    CHECK(near(pay[0], 1200) && near(pay[1], -300) && near(pay[2], -900));
}

TEST(bomb_pot_setting_leaves_an_ordinary_hand_alone) {
    GameConfig game;
    game.num_players = 5;
    HandState s{game};
    CHECK(s.street() == 0 && s.pot() == 150 && s.player_to_act() == 2);
}
