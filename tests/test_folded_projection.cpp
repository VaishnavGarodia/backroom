#include <atomic>
#include <algorithm>
#include <cmath>
#include <string>

#include "abstract_holdem.h"
#include "agents/players.h"
#include "blueprint/trainer.h"
#include "player/player.h"
#include "search/multi_subgame.h"
#include "test.h"

using namespace poker;

namespace {

struct ProjectionFixture {
    GameConfig game{6, 600, 50, 100};
    BetMenu menu = *BetMenu::parse("preflop 1+: allin\nflop 1+: allin\nturn 1+: allin\nriver 1+: allin\n", nullptr);
    TestBuckets buckets;
    std::optional<BlueprintFile> file;
    ProjectionFixture() {
        BlueprintTrainer trainer(game, menu, buckets, MccfrConfig::plain(), 77, 1);
        trainer.run(100);
        std::string error;
        export_blueprint(BlueprintPolicy{&trainer, nullptr}, testing::scratch("folded-projection.blueprint"), &error);
        const int counts[kNumStreets] = {5, 4, 4, 4};
        auto opened = BlueprintFile::open(testing::scratch("folded-projection.blueprint"), game, menu, counts, &error);
        if (opened) file.emplace(std::move(*opened));
    }
};

ProjectionFixture& fixture() {
    static ProjectionFixture f;
    return f;
}

bool identical(const HandState& a, const HandState& b) {
    std::vector<int> left, right;
    a.append_key(left);
    b.append_key(right);
    return left == right;
}

}  // namespace

TEST(folded_projection_preserves_real_blinds_button_and_every_street) {
    auto& f = fixture();
    CHECK(f.file.has_value());
    Rng rng(611);
    for (int count = 2; count <= 6; ++count) {
        GameConfig table = f.game;
        table.num_players = count;
        BlueprintPlayer player(f.game, table, f.menu, f.buckets, *f.file);
        auto hand = player.new_hand();
        HandState ledger(table);
        CHECK(hand.real().pot() == 150);
        CHECK(hand.on_tree());
        const int first = count == 2 ? 0 : 2;
        CHECK(hand.real().player_to_act() == first);
        CHECK(hand.abstract().player_to_act() == hand.abstract_seat(first));
        // HU button must map to the trained button, otherwise postflop order flips.
        CHECK(hand.abstract_seat(count == 2 ? 0 : count - 1) == 5);
        for (int street = 0; street < kNumStreets; ++street) {
            const int expected_first = street == 0 ? first : count == 2 ? 1 : 0;
            CHECK(hand.real().player_to_act() == expected_first);
            while (!ledger.is_terminal() && ledger.street() == street) {
                CHECK(identical(hand.real(), ledger));
                CHECK(hand.on_tree());
                CHECK(hand.abstract().player_to_act() == hand.abstract_seat(ledger.player_to_act()));
                hand.observe(Action::call(), rng);
                ledger.apply(Action::call());
            }
        }
        CHECK(identical(hand.real(), ledger));
        CHECK(hand.real().is_showdown() && hand.on_tree());
        CHECK(hand.real().pot() == count * 100);
        if (count == 2) CHECK(hand.abstract().pot() == 250); // abstract dead SB never enters the real ledger
        else CHECK(hand.abstract().pot() == count * 100);
    }
}

TEST(folded_projection_uneven_stacks_side_pots_and_actions_use_real_ledger) {
    auto& f = fixture();
    Rng rng(621);
    const Card hole[2] = {0, 5}, board[5] = {8, 13, 18, 23, 28};
    int decisions = 0;
    for (int count = 2; count <= 5; ++count) {
        GameConfig table = f.game;
        table.num_players = count;
        BlueprintPlayer player(f.game, table, f.menu, f.buckets, *f.file);
        for (int trial = 0; trial < 120; ++trial) {
            std::vector<int> stacks(static_cast<size_t>(count));
            for (int seat = 0; seat < count; ++seat) stacks[static_cast<size_t>(seat)] = 100 + static_cast<int>(rng.below(901));
            auto hand = player.new_hand(stacks);
            HandState ledger(table, stacks);
            while (!ledger.is_terminal()) {
                CHECK(identical(hand.real(), ledger));
                const Action answer = hand.decide(hole, board, rng);
                CHECK(ledger.is_legal(answer));
                ++decisions;
                std::vector<Action> legal;
                f.menu.actions(ledger, legal);
                const Action taken = trial % 2 ? answer : legal[rng.below(static_cast<uint32_t>(legal.size()))];
                hand.observe(taken, rng);
                ledger.apply(taken);
            }
            CHECK(identical(hand.real(), ledger));
            std::array<std::array<Card, 2>, kMaxSeats> holes{};
            for (int seat = 0; seat < count; ++seat) holes[static_cast<size_t>(seat)] = {static_cast<Card>(30 + 2 * seat), static_cast<Card>(31 + 2 * seat)};
            const std::array<Card, 5> full_board = {8, 13, 18, 23, 28};
            CHECK(hand.real().payoffs({holes.data(), static_cast<size_t>(count)}, full_board) ==
                  ledger.payoffs({holes.data(), static_cast<size_t>(count)}, full_board));
        }
    }
    CHECK(decisions > 1000);
}

TEST(folded_routing_eligibility_exact_larger_and_stack_bands) {
    RoutingPlayer::Route shallow, deep, four, six, two;
    shallow.min_players = shallow.max_players = deep.min_players = deep.max_players = 5;
    shallow.max_stack = 70;
    deep.min_stack = 70;
    four.min_players = four.max_players = 4;
    six.min_players = six.max_players = 6;
    two.min_players = two.max_players = 2;
    for (int actual = 2; actual <= 5; ++actual) {
        CHECK(RoutingPlayer::eligible(shallow, 5, actual, 69.99, true));
        CHECK(!RoutingPlayer::eligible(shallow, 5, actual, 70, true));
        CHECK(RoutingPlayer::eligible(deep, 5, actual, 70, true));
        CHECK(RoutingPlayer::eligible(shallow, 5, actual, 20, false) == (actual == 5));
    }
    CHECK(!RoutingPlayer::eligible(shallow, 5, 6, 20, true));
    CHECK(RoutingPlayer::eligible(four, 4, 3, 20, true));
    CHECK(RoutingPlayer::eligible(four, 4, 2, 20, true));
    CHECK(!RoutingPlayer::eligible(four, 4, 5, 20, true));
    CHECK(RoutingPlayer::eligible(six, 6, 6, 20, true));
    CHECK(RoutingPlayer::eligible(six, 6, 5, 20, true));
    CHECK(RoutingPlayer::eligible(two, 2, 2, 20, true));
    CHECK(!RoutingPlayer::eligible(two, 2, 3, 20, true));
}

TEST(folded_routing_prefers_exact_then_nearest_larger_independent_of_written_order) {
    const auto choose = [](std::vector<int> counts, int actual, bool folded = true) {
        for (int& count : counts) {
            RoutingPlayer::Route route;
            route.min_players = route.max_players = count;
            if (!RoutingPlayer::eligible(route, count, actual, 100, folded)) count = 0;
        }
        return RoutingPlayer::preferred_route(counts, folded);
    };
    CHECK(choose({6, 5, 4, 2}, 2) == 3); // dedicated heads-up wins even when listed last
    CHECK(choose({6, 5, 4, 2}, 3) == 2); // future four-player supersedes five and six
    CHECK(choose({6, 5, 4, 2}, 4) == 2);
    CHECK(choose({6, 5, 4, 2}, 5) == 1);
    CHECK(choose({6, 5, 4, 2}, 6) == 0);
    CHECK(choose({6, 2}, 4) == 0); // missing intermediate models do not prevent projection
    CHECK(choose({6, 4}, 2) == 1);
    CHECK(choose({5, 5, 6}, 3) == 0); // equal-count ties keep configuration order
    CHECK(choose({5, 2}, 6) == -1); // never project into a smaller model
    CHECK(choose({5, 2}, 4, false) == -1); // opt-in only
    CHECK(RoutingPlayer::preferred_route({}, true) == -1);
}

TEST(folded_projection_search_rollout_maps_buckets_choices_and_payoffs) {
    auto& f = fixture();
    for (int count : {2, 3, 4, 5}) {
        GameConfig table = f.game;
        table.num_players = count;
        BlueprintPlayer player(f.game, table, f.menu, f.buckets, *f.file);
        auto hand = player.new_hand();
        Rng observing(9);
        while (hand.real().street() == 0) hand.observe(Action::call(), observing);
        CHECK(hand.on_tree());
        BlueprintRollout::Leaf projected(hand.abstract());
        projected.players = count;
        projected.decision = hand.decision();
        projected.folded = hand.real().folded_mask();
        projected.scale = static_cast<double>(hand.real().pot()) / hand.abstract().pot();
        BlueprintRollout::Leaf direct(hand.abstract());
        direct.players = 6;
        direct.decision = hand.decision();
        direct.folded = hand.abstract().folded_mask();
        SampledDeal real_deal, abstract_deal;
        uint8_t real_choice[kMaxSeats]{}, abstract_choice[kMaxSeats]{};
        for (int mapped = 0; mapped < 6; ++mapped) {
            projected.abstract_to_real[static_cast<size_t>(mapped)] = hand.real_seat(mapped);
            direct.committed[static_cast<size_t>(mapped)] = hand.abstract().committed(mapped);
        }
        for (int seat = 0; seat < count; ++seat) {
            const int mapped = hand.abstract_seat(seat);
            projected.real_to_abstract[static_cast<size_t>(seat)] = mapped;
            projected.committed[static_cast<size_t>(seat)] = hand.real().committed(seat);
            real_choice[seat] = static_cast<uint8_t>(seat % 4);
            abstract_choice[mapped] = real_choice[seat];
            real_deal.strength[static_cast<size_t>(seat)] = static_cast<uint32_t>(seat + 100);
            abstract_deal.strength[static_cast<size_t>(mapped)] = real_deal.strength[static_cast<size_t>(seat)];
            for (int street = 0; street < 4; ++street) {
                real_deal.bucket[static_cast<size_t>(seat)][static_cast<size_t>(street)] = static_cast<int16_t>(seat % 4);
                abstract_deal.bucket[static_cast<size_t>(mapped)][static_cast<size_t>(street)] = static_cast<int16_t>(seat % 4);
            }
        }
        BlueprintRollout rollout(player);
        for (int seat = 0; seat < count; ++seat) {
            HandState scratch(f.game), other(f.game);
            std::vector<Action> actions, other_actions;
            Rng a(642), b(642);
            const double result = rollout.value(projected, real_deal, real_choice, seat, a, scratch, actions);
            const int mapped = hand.abstract_seat(seat);
            const double abstract_result = rollout.value(direct, abstract_deal, abstract_choice, mapped, b, other, other_actions);
            const double expected = -hand.real().committed(seat) + projected.scale * (abstract_result + hand.abstract().committed(mapped));
            CHECK(std::isfinite(result) && std::fabs(result - expected) < 1e-8);
            // Told to stop, the hand is given up before the first read of
            // the blueprint and nothing is played; told nothing, it is
            // played as it is without the flag.
            const std::atomic<bool> stop{true}, go{false};
            HandState untouched(f.game), played(f.game);
            Rng c(642), d(642);
            CHECK(rollout.value(direct, abstract_deal, abstract_choice, mapped, c, untouched, other_actions, &stop) == 0 && !untouched.is_terminal());
            CHECK(rollout.value(direct, abstract_deal, abstract_choice, mapped, d, played, other_actions, &go) == abstract_result && played.is_terminal());
        }
    }
}

// ---------- a larger hand played as a smaller one (without_folded) ----------

TEST(without_folded_seat_gives_the_same_hand_with_a_seat_fewer) {
    // Random six-handed hands with uneven stacks. At every decision where a
    // seat has folded before the flop with no chips in, the reduced hand must
    // be the real one in everything a player can act on: who is to act, the
    // pot, what it costs to call, and the bets allowed.
    GameConfig game;
    game.num_players = 6;
    Rng rng(77);
    long reduced_decisions = 0, plain_decisions = 0, wrong = 0;
    for (int hand = 0; hand < 3000; ++hand) {
        std::vector<int> stacks;
        for (int s = 0; s < 6; ++s) stacks.push_back(2000 + static_cast<int>(rng.below(60000)));
        HandState state(game, stacks);
        DecisionRequest request;
        request.game = game;
        request.stacks = stacks;
        while (!state.is_terminal()) {
            request.position = state.player_to_act();
            request.state = &state;
            DecisionRequest smaller;
            if (RoutingPlayer::without_folded_seat(request, smaller)) {
                ++reduced_decisions;
                wrong += smaller.game.num_players != 5 || smaller.stacks.size() != 5 || smaller.history.size() + 1 != request.history.size();
                HandState replay(smaller.game, smaller.stacks);
                bool legal = true;
                for (const Action a : smaller.history) {
                    legal = legal && !replay.is_terminal() && replay.is_legal(a);
                    if (legal) replay.apply(a);
                }
                wrong += !legal;
                if (legal && !replay.is_terminal()) {
                    wrong += replay.player_to_act() != smaller.position || replay.pot() != state.pot() || replay.call_amount() != state.call_amount() ||
                             replay.street() != state.street() || replay.min_raise_to() != state.min_raise_to() ||
                             replay.max_raise_to() != state.max_raise_to() || replay.can_raise() != state.can_raise();
                } else {
                    ++wrong;
                }
            } else {
                ++plain_decisions;
            }
            // A random legal action, folds common enough to empty seats early.
            Action action = Action::call();
            const uint64_t roll = rng.below(10);
            if (roll < 4 && state.is_legal(Action::fold())) action = Action::fold();
            else if (roll >= 8 && state.can_raise()) {
                const int low = std::min(state.min_raise_to(), state.max_raise_to());
                action = Action::raise(low + static_cast<int>(rng.below(static_cast<uint64_t>(state.max_raise_to() - low + 1))));
            }
            if (!state.is_legal(action)) action = Action::call();
            request.history.push_back(action);
            state.apply(action);
        }
    }
    CHECK(wrong == 0 && reduced_decisions > 2000 && plain_decisions > 2000);
}

TEST(without_folded_seat_leaves_dead_money_and_short_tables_alone) {
    GameConfig game;
    game.num_players = 6;
    DecisionRequest request, smaller;
    request.game = game;
    request.stacks.assign(6, 30000);
    const auto asked = [&](std::vector<Action> history, int position) {
        request.history = std::move(history);
        request.position = position;
        return RoutingPlayer::without_folded_seat(request, smaller);
    };
    // Nobody has folded.
    CHECK(!asked({}, 2) && !asked({Action::raise(250), Action::call()}, 4));
    // The first seat folds with nothing in: the hand is five-handed from the next seat's view.
    CHECK(asked({Action::fold()}, 3) && smaller.position == 2 && smaller.history.empty() && smaller.game.num_players == 5);
    // Two fold, a raise: one fold is left out, the other stays in the history.
    CHECK(asked({Action::fold(), Action::fold(), Action::raise(300)}, 5) && smaller.position == 4 && smaller.history.size() == 2 &&
          smaller.history[0].type == ActionType::Fold && smaller.history[1].raise_to == 300);
    // A raiser in front, then a fold behind: the folder is left out and the seats in front keep their numbers.
    CHECK(asked({Action::raise(250), Action::fold()}, 4) && smaller.position == 3 && smaller.history.size() == 1 && smaller.history[0].raise_to == 250);
    // Only the blinds have folded: their chips are in the pot.
    CHECK(!asked({Action::raise(250), Action::call(), Action::call(), Action::call(), Action::fold(), Action::fold()}, 2));
    // A limper who folds to a raise left chips in: never reduced.
    CHECK(!asked({Action::call(), Action::raise(400), Action::call(), Action::call(), Action::call(), Action::call(), Action::fold()}, 3));
    // Three-handed would become heads-up, where the blinds sit differently.
    request.game.num_players = 3;
    request.stacks.assign(3, 30000);
    CHECK(!asked({Action::fold()}, 0));
}
