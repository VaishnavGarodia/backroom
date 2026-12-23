#include <cmath>
#include <string_view>

#include "core/rng.h"
#include "search/subgame.h"
#include "test.h"

using namespace poker;

namespace {

const char* kSearchMenu = "preflop 1+: allin\nflop 1+: allin\nturn 1: 1/2 1 allin\nturn 2+: allin\nriver 1: 1/2 1 allin\nriver 2+: allin\n";
const char* kAllInMenu = "preflop 1+: allin\nflop 1+: allin\nturn 1+: allin\nriver 1+: allin\n";

std::vector<Card> cards(std::string_view text) {
    std::vector<Card> out;
    for (size_t i = 0; i + 1 < text.size(); i += 3) out.push_back(*parse_card(text.substr(i, 2)));
    return out;
}

// Heads-up, checked down to the start of `street` (2 = turn, 3 = river) after
// a raise to `raise_to` before the flop that was called.
HandState checked_to(int street, int stack, int raise_to) {
    GameConfig game;
    game.num_players = 2;
    game.starting_stack = stack;
    HandState state(game);
    state.apply(Action::raise(raise_to));
    state.apply(Action::call());
    while (state.street() < street) state.apply(Action::call());
    return state;
}

Range uniform() {
    Range r;
    r.fill(1.0f);
    return r;
}

}  // namespace

TEST(search_pair_numbering) {
    const auto& pairs = hole_pairs();
    int wrong = 0;
    for (int h = 0; h < kNumHoleCardPairs; ++h) {
        wrong += hole_pair_index(pairs[static_cast<size_t>(h)][0], pairs[static_cast<size_t>(h)][1]) != h;
        wrong += hole_pair_index(pairs[static_cast<size_t>(h)][1], pairs[static_cast<size_t>(h)][0]) != h;
    }
    CHECK(wrong == 0);
}

TEST(search_finds_the_textbook_bluffing_frequencies) {
    // The river, pot 2,000, 2,000 behind, all-in the only bet. The first
    // player holds either the nuts or nothing, equally often; the second
    // holds a hand that beats only the bluff. The known solution: always bet
    // the nuts, bluff half the time, and call half the time.
    const auto board = cards("2c 2d 7h 8s Kc");
    const auto nuts = cards("2h 2s"), air = cards("3h 4h"), catcher = cards("Ad Qd");
    const HandState root = checked_to(3, 3000, 1000);
    CHECK(root.street() == 3 && root.player_to_act() == 1 && root.pot() == 2000);
    Range reach[2];
    reach[0].fill(0), reach[1].fill(0);
    reach[1][static_cast<size_t>(hole_pair_index(nuts[0], nuts[1]))] = 1;
    reach[1][static_cast<size_t>(hole_pair_index(air[0], air[1]))] = 1;
    reach[0][static_cast<size_t>(hole_pair_index(catcher[0], catcher[1]))] = 1;
    const BetMenu menu = *BetMenu::parse(kAllInMenu, nullptr);
    Subgame game(root, board.data(), 5, menu, reach);
    game.solve(3000);

    std::vector<float> sigma;
    game.strategy(0, sigma);
    const size_t n = game.actions(0).size();
    CHECK(n == 2 && game.actions(0)[1].type == ActionType::Raise);
    const float bet_nuts = sigma[static_cast<size_t>(hole_pair_index(nuts[0], nuts[1])) * n + 1];
    const float bet_air = sigma[static_cast<size_t>(hole_pair_index(air[0], air[1])) * n + 1];
    CHECK(bet_nuts > 0.97f);
    CHECK(std::fabs(bet_air - 0.5f) < 0.05f);

    const int facing = game.child_decision(0, 1);
    CHECK(facing > 0 && game.player(facing) == 0);
    game.strategy(facing, sigma);
    const size_t m = game.actions(facing).size();
    CHECK(m == 2 && game.actions(facing)[0].type == ActionType::Fold);
    CHECK(std::fabs(sigma[static_cast<size_t>(hole_pair_index(catcher[0], catcher[1])) * m + 1] - 0.5f) < 0.05f);
    CHECK(game.exploitability() < 0.005);
}

TEST(search_river_solution_cannot_be_exploited) {
    const auto board = cards("Qs 9d 4c 4h Jd");
    const HandState root = checked_to(3, 10000, 300);
    const Range reach[2] = {uniform(), uniform()};
    const BetMenu menu = *BetMenu::parse(kSearchMenu, nullptr);
    Subgame game(root, board.data(), 5, menu, reach);
    game.solve(5);
    const double early = game.exploitability();
    game.solve(295);
    const double late = game.exploitability();
    // Within 1% of the pot after 300 iterations (stacks are 16 pots deep), and far better than at the start.
    CHECK(late < 0.01 && late < early / 5 && late >= -1e-6);
    // Both players' strategies are proper probabilities.
    std::vector<float> sigma;
    game.strategy(0, sigma);
    const size_t n = game.actions(0).size();
    int bad = 0;
    for (int h = 0; h < kNumHoleCardPairs; ++h) {
        float sum = 0;
        for (size_t a = 0; a < n; ++a) sum += sigma[static_cast<size_t>(h) * n + a];
        bad += std::fabs(sum - 1) > 1e-4f;
    }
    CHECK(bad == 0);
}

TEST(search_turn_solution_cannot_be_exploited) {
    // From the turn the river card is still to come: 48 separate rivers.
    const auto board = cards("Qs 9d 4c Jd");
    const HandState root = checked_to(2, 10000, 300);
    // Uneven ranges: one player holds more of the high cards.
    Range reach[2] = {uniform(), uniform()};
    const auto& pairs = hole_pairs();
    for (int h = 0; h < kNumHoleCardPairs; ++h) {
        if (rank_of(pairs[static_cast<size_t>(h)][0]) < 6 && rank_of(pairs[static_cast<size_t>(h)][1]) < 6) reach[1][static_cast<size_t>(h)] = 0.2f;
    }
    const BetMenu menu = *BetMenu::parse(kSearchMenu, nullptr);
    Subgame game(root, board.data(), 4, menu, reach, 2);
    game.solve(3);
    const double early = game.exploitability();
    game.solve(57);
    const double late = game.exploitability();
    CHECK(late < 0.15 && late < early / 3 && late >= -1e-6);
}

// ---------- search inside a hand ----------

#include "abstract_holdem.h"
#include "blueprint/trainer.h"
#include "search/search_hand.h"

namespace {

const char* kPlayMenu = "preflop 1+: 2x 3x 4x allin\nflop 1: 1/3 2/3 1 allin\nflop 2+: 2x 3x 4x allin\n"
                        "turn 1: 1/3 2/3 1 allin\nturn 2+: 2x 3x 4x allin\nriver 1: 1/3 2/3 1 allin\nriver 2+: 2x 3x 4x allin\n";

struct SearchFixture {
    GameConfig game;
    BetMenu menu = *BetMenu::parse(kPlayMenu, nullptr);
    BetMenu search_menu = *BetMenu::parse(kSearchMenu, nullptr);
    TestBuckets buckets;
    std::optional<BlueprintFile> file;
    std::optional<BlueprintPlayer> player;
    SearchSettings settings;
    SearchFixture() {
        game.num_players = 2;
        game.starting_stack = 2000;
        BlueprintTrainer trainer(game, menu, buckets, MccfrConfig::plain(), 1, 2);
        trainer.run(20000);
        std::string error;
        export_blueprint(BlueprintPolicy{&trainer, nullptr}, testing::scratch("search.blueprint"), &error);
        const int counts[kNumStreets] = {buckets.num_buckets(0), buckets.num_buckets(1), buckets.num_buckets(2), buckets.num_buckets(3)};
        if (auto opened = BlueprintFile::open(testing::scratch("search.blueprint"), game, menu, counts, &error)) file.emplace(std::move(*opened));
        player.emplace(game, menu, buckets, *file);
        settings.first_street = 2;
        settings.turn_menu = settings.river_menu = &search_menu;
        settings.turn_seconds = 0.02;
        settings.river_seconds = 0.02;
        settings.threads = 2;
    }
};

}  // namespace

TEST(search_hand_plays_legal_hands_and_keeps_ranges) {
    static SearchFixture f;
    Rng rng(8);
    int illegal = 0, solved_hands = 0, own_hand_ruled_out = 0, hands_to_turn = 0;
    for (int h = 0; h < 120; ++h) {
        Card cards[9];
        uint64_t used = 0;
        for (int i = 0; i < 9;) {
            const auto c = static_cast<Card>(rng.below(kNumCards));
            if (used >> c & 1) continue;
            used |= 1ull << c;
            cards[i++] = c;
        }
        const Card* board = cards + 4;
        // Seat 0 searches from the turn; seat 1 bets any legal amount at random.
        SearchHand hand(*f.player, f.buckets, *f.file, f.settings, {2000, 2000});
        bool reached_turn = false;
        while (!hand.real().is_terminal()) {
            const HandState& state = hand.real();
            reached_turn = reached_turn || state.street() >= 2;
            Action action = Action::call();
            if (state.player_to_act() == 0) {
                action = hand.decide(cards, board, rng);
                // The hand actually held must still be possible in its own range.
                own_hand_ruled_out += hand.range(0)[static_cast<size_t>(hole_pair_index(cards[0], cards[1]))] < 0;
            } else {
                // Checks and calls up to the turn, then bets any legal amount at random.
                const uint32_t pick = state.street() < 2 ? 1 : rng.below(3);
                const int low = std::min(state.min_raise_to(), state.max_raise_to()), high = state.max_raise_to();
                if (pick == 2 && high > state.bet_to() && state.raise_can_be_called()) {
                    action = Action::raise(low + static_cast<int>(rng.below(static_cast<uint32_t>(high - low + 1))));
                }
            }
            illegal += !state.is_legal(action);
            if (!state.is_legal(action)) break;
            hand.observe(action, board, rng);
        }
        hands_to_turn += reached_turn;
        solved_hands += hand.solves() > 0;
    }
    CHECK(illegal == 0);
    CHECK(own_hand_ruled_out == 0);
    // Whenever seat 0 had to act on the turn or river, it searched.
    CHECK(hands_to_turn > 10 && solved_hands > 5 && solved_hands <= hands_to_turn);
}

TEST(search_hand_before_the_turn_is_the_blueprint) {
    static SearchFixture f;
    // With the same random numbers, the first action matches the plain blueprint player's.
    Rng a(21), b(21);
    const auto hole = cards("As Kd");
    SearchHand searching(*f.player, f.buckets, *f.file, f.settings, {2000, 2000});
    auto plain = f.player->new_hand();
    const Action first = searching.decide(hole.data(), nullptr, a);
    const Action expected = plain.decide(hole.data(), nullptr, b);
    CHECK(first.type == expected.type && first.raise_to == expected.raise_to);
    CHECK(searching.solves() == 0);
    // Its whole-range strategy for this decision is a set of proper probabilities.
    std::vector<Action> actions;
    std::vector<float> probability;
    CHECK(searching.strategy(nullptr, actions, probability));
    float sum = 0;
    for (size_t i = 0; i < actions.size(); ++i) sum += probability[static_cast<size_t>(hole_pair_index(hole[0], hole[1])) * actions.size() + i];
    CHECK(std::fabs(sum - 1) < 1e-4f);
}

TEST(search_hand_plays_three_players_from_the_blueprint_and_keeps_no_ranges) {
    // There are two ranges. A hand with more seats must play the blueprint
    // without touching them: it once wrote past the end for seat 2 and up.
    GameConfig game;
    game.num_players = 3;
    game.starting_stack = 2000;
    const BetMenu menu = *BetMenu::parse(kPlayMenu, nullptr);
    TestBuckets buckets;
    BlueprintTrainer trainer(game, menu, buckets, MccfrConfig::plain(), 1, 2);
    trainer.run(20000);
    std::string error;
    CHECK(export_blueprint(BlueprintPolicy{&trainer, nullptr}, testing::scratch("search3.blueprint"), &error));
    const int counts[kNumStreets] = {buckets.num_buckets(0), buckets.num_buckets(1), buckets.num_buckets(2), buckets.num_buckets(3)};
    auto file = BlueprintFile::open(testing::scratch("search3.blueprint"), game, menu, counts, &error);
    CHECK(file.has_value());
    if (!file) return;
    const BlueprintPlayer player(game, menu, buckets, *file);
    const SearchSettings settings;  // no search
    Rng rng(21);
    int illegal = 0, ranges_touched = 0, actions = 0;
    for (int h = 0; h < 200; ++h) {
        Card cards[11];
        uint64_t used = 0;
        for (int i = 0; i < 11;) {
            const auto c = static_cast<Card>(rng.below(kNumCards));
            if (used >> c & 1) continue;
            used |= 1ull << c;
            cards[i++] = c;
        }
        const Card* board = cards + 6;
        SearchHand hand(player, buckets, *file, settings, {2000, 2000, 2000});
        while (!hand.real().is_terminal()) {
            const Action action = hand.decide(cards + 2 * hand.real().player_to_act(), board, rng);
            illegal += !hand.real().is_legal(action);
            if (!hand.real().is_legal(action)) break;
            hand.observe(action, board, rng);
            ++actions;
        }
        for (int p = 0; p < 2; ++p) {
            for (const float weight : hand.range(p)) ranges_touched += weight != 1.0f;
        }
    }
    CHECK(illegal == 0 && ranges_touched == 0 && actions > 600);
}

TEST(search_hand_keeps_ranges_for_a_blueprint_engine_when_asked) {
    // An engine that never searches keeps no ranges unless a tool asks: the
    // local best response read them as uniform and lost to every blueprint.
    GameConfig game;
    game.num_players = 2;
    game.starting_stack = 2000;
    const BetMenu menu = *BetMenu::parse(kPlayMenu, nullptr);
    TestBuckets buckets;
    BlueprintTrainer trainer(game, menu, buckets, MccfrConfig::plain(), 1, 1);
    trainer.run(20000);
    std::string error;
    CHECK(export_blueprint(BlueprintPolicy{&trainer, nullptr}, testing::scratch("search2.blueprint"), &error));
    const int counts[kNumStreets] = {buckets.num_buckets(0), buckets.num_buckets(1), buckets.num_buckets(2), buckets.num_buckets(3)};
    auto file = BlueprintFile::open(testing::scratch("search2.blueprint"), game, menu, counts, &error);
    CHECK(file.has_value());
    if (!file) return;
    const BlueprintPlayer player(game, menu, buckets, *file);
    const SearchSettings settings;  // no search
    Rng rng(22);
    int touched = 0, untouched = 0, own_hand_ruled_out = 0;
    for (int h = 0; h < 100; ++h) {
        Card cards[9];
        uint64_t used = 0;
        for (int i = 0; i < 9;) {
            const auto c = static_cast<Card>(rng.below(kNumCards));
            if (used >> c & 1) continue;
            used |= 1ull << c;
            cards[i++] = c;
        }
        const Card* board = cards + 4;
        SearchHand asked(player, buckets, *file, settings, {2000, 2000}), plain(player, buckets, *file, settings, {2000, 2000});
        asked.keep_ranges();
        Rng play(100 + static_cast<uint64_t>(h)), follow(200 + static_cast<uint64_t>(h));
        while (!asked.real().is_terminal()) {
            const Action action = asked.decide(cards + 2 * asked.real().player_to_act(), board, play);
            asked.observe(action, board, play);
            plain.observe(action, board, follow);
        }
        for (int p = 0; p < 2; ++p) {
            for (const float weight : asked.range(p)) touched += weight != 1.0f;
            for (const float weight : plain.range(p)) untouched += weight != 1.0f;
            own_hand_ruled_out += asked.range(p)[static_cast<size_t>(hole_pair_index(cards[2 * p], cards[2 * p + 1]))] <= 0;
        }
    }
    // The hand held stays possible in its own range, but for the few hands
    // where a bet of this short-stacked toy game is all-in at the table and
    // is followed as the all-in, which the hand never made in the strategy.
    CHECK(touched > 1000 && untouched == 0 && own_hand_ruled_out <= 30);
}

// ---------- search with any number of players ----------

#include "search/multi_subgame.h"

namespace {

struct ThreeFixture {
    GameConfig game;
    BetMenu menu = *BetMenu::parse(kPlayMenu, nullptr);
    TestBuckets buckets;
    std::optional<BlueprintFile> file;
    std::optional<BlueprintPlayer> player;
    ThreeFixture() {
        game.num_players = 3;
        game.starting_stack = 2000;
        BlueprintTrainer trainer(game, menu, buckets, MccfrConfig::plain(), 1, 2);
        trainer.run(20000);
        std::string error;
        export_blueprint(BlueprintPolicy{&trainer, nullptr}, testing::scratch("multi3.blueprint"), &error);
        const int counts[kNumStreets] = {buckets.num_buckets(0), buckets.num_buckets(1), buckets.num_buckets(2), buckets.num_buckets(3)};
        if (auto opened = BlueprintFile::open(testing::scratch("multi3.blueprint"), game, menu, counts, &error)) file.emplace(std::move(*opened));
        player.emplace(game, menu, buckets, *file);
    }
};

ThreeFixture& three() {
    static ThreeFixture f;
    return f;
}

}  // namespace

TEST(multi_search_finds_the_textbook_bluffing_frequencies) {
    // The same spot as the heads-up solver's test, solved by sampling.
    static SearchFixture f;
    const auto board = cards("2c 2d 7h 8s Kc");
    const auto nuts = cards("2h 2s"), air = cards("3h 4h"), catcher = cards("Ad Qd");
    const HandState root = checked_to(3, 3000, 1000);
    std::vector<Range> ranges(2);
    ranges[0].fill(0), ranges[1].fill(0);
    ranges[1][static_cast<size_t>(hole_pair_index(nuts[0], nuts[1]))] = 1;
    ranges[1][static_cast<size_t>(hole_pair_index(air[0], air[1]))] = 1;
    ranges[0][static_cast<size_t>(hole_pair_index(catcher[0], catcher[1]))] = 1;
    const BetMenu menu = *BetMenu::parse(kAllInMenu, nullptr);
    MultiSubgame::Options options;
    options.range_floor = 0;
    MultiSubgame game(root, board.data(), 5, menu, *f.player, ranges, {}, options);
    game.solve(200000);

    std::vector<float> sigma;
    game.average_strategy(0, sigma);
    const size_t n = game.actions(0).size();
    CHECK(n == 2 && game.actions(0)[1].type == ActionType::Raise && game.player(0) == 1);
    CHECK(sigma[static_cast<size_t>(hole_pair_index(nuts[0], nuts[1])) * n + 1] > 0.97f);
    CHECK(std::fabs(sigma[static_cast<size_t>(hole_pair_index(air[0], air[1])) * n + 1] - 0.5f) < 0.05f);
    const int facing = game.child_decision(0, 1);
    CHECK(facing > 0 && game.player(facing) == 0);
    game.average_strategy(facing, sigma);
    const size_t m = game.actions(facing).size();
    CHECK(m == 2 && game.actions(facing)[0].type == ActionType::Fold);
    CHECK(std::fabs(sigma[static_cast<size_t>(hole_pair_index(catcher[0], catcher[1])) * m + 1] - 0.5f) < 0.05f);
}

TEST(multi_search_three_players_to_the_end_of_the_hand) {
    // Three players on the river, pot 900, 1,700 behind. Whoever holds the
    // nuts must never fold them and must not check them back when last to act.
    ThreeFixture& f = three();
    HandState root(f.game);
    root.apply(Action::raise(300));
    root.apply(Action::call());
    root.apply(Action::call());
    while (root.street() < 3) root.apply(Action::call());
    CHECK(root.street() == 3 && root.players_in_hand() == 3 && root.pot() == 900);
    const auto board = cards("2c 2d 7h 8s Kc");
    const auto nuts = cards("2h 2s");
    const int nut_pair = hole_pair_index(nuts[0], nuts[1]);
    std::vector<Range> ranges(3, uniform());
    const BetMenu menu = *BetMenu::parse("preflop 1+: allin\nflop 1+: allin\nturn 1+: allin\nriver 1: 1 allin\nriver 2+: allin\n", nullptr);
    MultiSubgame::Options options;
    options.hero = 2;
    options.hero_pair = nut_pair;
    MultiSubgame game(root, board.data(), 5, menu, *f.player, ranges, {}, options);
    CHECK(game.num_leaves() == 0 && game.num_decisions() > 10);
    game.solve(60000);

    // Seat 0 checks, seat 1 checks, seat 2 holds the nuts: it bets.
    int node = 0;
    CHECK(game.player(node) == 0);
    node = game.child_decision(node, 0);
    CHECK(game.player(node) == 1);
    node = game.child_decision(node, 0);
    CHECK(game.player(node) == 2 && game.actions(node)[0].type == ActionType::Call);
    double sigma[16];
    game.current_strategy(node, nut_pair, sigma);
    CHECK(sigma[0] < 0.05);
    std::vector<float> average;
    game.average_strategy(node, average);
    const size_t n = game.actions(node).size();
    int bad = 0;
    for (int h = 0; h < kNumHoleCardPairs; ++h) {
        float sum = 0;
        for (size_t a = 0; a < n; ++a) sum += average[static_cast<size_t>(h) * n + a];
        bad += std::fabs(sum - 1) > 1e-4f;
    }
    CHECK(bad == 0);
    // Facing an all-in from seat 0 and a fold, the nuts call.
    const std::vector<Action>& first = game.actions(0);
    const int shove = static_cast<int>(first.size()) - 1;
    CHECK(first[static_cast<size_t>(shove)].type == ActionType::Raise);
    int facing = game.child_decision(game.child_decision(0, shove), 0);
    CHECK(facing > 0 && game.player(facing) == 2 && game.actions(facing)[0].type == ActionType::Fold);
    game.current_strategy(facing, nut_pair, sigma);
    CHECK(sigma[0] < 0.02);
}

TEST(multi_search_depth_limit_and_continuation_strategies) {
    ThreeFixture& f = three();
    // Leaning multiplies one kind of action by five and renormalizes.
    const std::vector<Action> kinds = {Action::fold(), Action::call(), Action::raise(500), Action::raise(900)};
    double sigma[4] = {0.1, 0.5, 0.2, 0.2};
    BlueprintRollout::lean(sigma, kinds, 1);
    CHECK(std::fabs(sigma[0] - 0.5 / 1.4) < 1e-9 && std::fabs(sigma[0] + sigma[1] + sigma[2] + sigma[3] - 1) < 1e-9);
    double raising[4] = {0.1, 0.5, 0.2, 0.2};
    BlueprintRollout::lean(raising, kinds, 3);
    CHECK(std::fabs(raising[2] - 1.0 / 2.6) < 1e-9 && std::fabs(raising[3] - 1.0 / 2.6) < 1e-9);

    // The flop with three players, limited to the round and to two raises.
    BlueprintPlayer::Hand at_root = f.player->new_hand();
    Rng rng(4);
    for (const Action a : {Action::raise(300), Action::call(), Action::call()}) at_root.observe(a, rng);
    const HandState root = at_root.real();
    CHECK(root.street() == 1 && root.players_in_hand() == 3 && at_root.decision() >= 0);
    const auto board = cards("Qs 9d 4c");
    const auto held = cards("Qd Qh");
    const int set = hole_pair_index(held[0], held[1]);
    std::vector<Range> ranges(3, uniform());
    const BetMenu menu = *BetMenu::parse("preflop 1+: allin\nflop 1: 1/2 1\nflop 2+: 1 allin\nturn 1+: allin\nriver 1+: allin\n", nullptr);
    MultiSubgame::Options options;
    options.leaf_at_round_end = true;
    options.leaf_after_raises = 2;
    options.hero = 0;
    options.hero_pair = set;
    MultiSubgame game(root, board.data(), 3, menu, *f.player, ranges, {}, options, &at_root);
    CHECK(game.num_leaves() > 5 && game.path_node() == 0);
    game.solve(4000);
    double now[16];
    game.current_strategy(0, set, now);
    double sum = 0;
    for (size_t a = 0; a < game.actions(0).size(); ++a) sum += now[a];
    CHECK(std::fabs(sum - 1) < 1e-9);

    // Solving to a time: each call adds passes and ends near its time (one
    // thread keeps the clock for the workers, multi_subgame.cpp).
    {
        const int64_t before = game.passes();
        const auto from = std::chrono::steady_clock::now();
        game.solve_for(0.1, 1);
        const int64_t middle = game.passes();
        game.solve_for(0.05, 1);
        const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - from).count();
        CHECK(middle > before && game.passes() > middle && took >= 0.15 && took < 1.0);
    }

    // Solved again after the hero bet and was raised off the menu: the tree
    // holds the real raise, and the hero's own bet keeps the probabilities
    // it was played with for the hand it holds.
    const Action bet = game.actions(0)[1];
    CHECK(bet.type == ActionType::Raise);
    HandState after = root;
    after.apply(bet);
    const Action odd = Action::raise(after.min_raise_to() + 37);
    CHECK(after.is_legal(odd));
    MultiSubgame::Frozen frozen;
    frozen.depth = 0;
    for (size_t a = 0; a < game.actions(0).size(); ++a) frozen.played.emplace_back(game.actions(0)[a], a == 1 ? 0.7f : a == 0 ? 0.3f : 0.0f);
    options.frozen = {frozen};
    MultiSubgame again(root, board.data(), 3, menu, *f.player, ranges, {bet, odd}, options, &at_root);
    again.solve(2000);
    again.current_strategy(0, set, now);
    CHECK(std::fabs(now[0] - 0.3) < 1e-6 && std::fabs(now[1] - 0.7) < 1e-6);
    const int raised = again.child_decision(0, 1);
    CHECK(raised > 0 && again.action_index(raised, odd) >= 0);
    CHECK(again.path_node() > 0 && again.player(again.path_node()) == 2);
    // Another hand at the same decision is not frozen.
    again.current_strategy(0, hole_pair_index(cards("2c 3c")[0], cards("2c 3c")[1]), now);
    CHECK(!(std::fabs(now[0] - 0.3) < 1e-6 && std::fabs(now[1] - 0.7) < 1e-6));
}

TEST(search_hand_three_players_searches_every_round) {
    // Seat 0 searches from the flop, and before the flop after an odd raise;
    // the other two seats bet any legal amount at random.
    ThreeFixture& f = three();
    const BetMenu menu = *BetMenu::parse("preflop 1: 1/2 1\npreflop 2+: allin\nflop 1: 1/2 1\nflop 2+: allin\n"
                                         "turn 1: 1\nturn 2+: allin\nriver 1: 1\nriver 2+: allin\n", nullptr);
    const BetMenu exact_menu = *BetMenu::parse(kSearchMenu, nullptr);
    SearchSettings settings;
    settings.first_street = 1;
    settings.multi_menu = &menu;
    settings.multi_passes = 300;
    settings.search_preflop = true;
    settings.turn_menu = settings.river_menu = &exact_menu;
    settings.turn_iterations = 3;
    settings.river_iterations = 10;
    Rng rng(77);
    int illegal = 0, solved_hands = 0, searched_decisions = 0, own_hand_ruled_out = 0, bad_ranges = 0;
    for (int h = 0; h < 60; ++h) {
        Card cards[11];
        uint64_t used = 0;
        for (int i = 0; i < 11;) {
            const auto c = static_cast<Card>(rng.below(kNumCards));
            if (used >> c & 1) continue;
            used |= 1ull << c;
            cards[i++] = c;
        }
        const Card* board = cards + 6;
        SearchHand hand(*f.player, f.buckets, *f.file, settings, {2000, 2000, 2000});
        while (!hand.real().is_terminal()) {
            const HandState& state = hand.real();
            Action action = Action::call();
            if (state.player_to_act() == 0) {
                const int before = hand.solves();
                action = hand.decide(cards, board, rng);
                searched_decisions += state.street() >= 1;
                (void)before;
                own_hand_ruled_out += hand.range(0)[static_cast<size_t>(hole_pair_index(cards[0], cards[1]))] < 0;
            } else {
                const uint32_t pick = rng.below(4);
                const int low = std::min(state.min_raise_to(), state.max_raise_to()), high = state.max_raise_to();
                if (pick == 3 && high > state.bet_to() && state.raise_can_be_called()) {
                    // Small odd raises, so that hands last and the sizes are off every menu.
                    const int top = std::min(high, low + 150);
                    action = Action::raise(low + static_cast<int>(rng.below(static_cast<uint32_t>(top - low + 1))));
                } else if (pick == 0 && state.call_amount() > 0 && rng.below(3) == 0) {
                    action = Action::fold();
                }
            }
            illegal += !state.is_legal(action);
            if (!state.is_legal(action)) break;
            hand.observe(action, board, rng);
        }
        solved_hands += hand.solves() > 0;
        for (int p = 0; p < 3; ++p) {
            const Range range = hand.range(p);
            float top = 0;
            for (const float weight : range) top = std::max(top, weight), bad_ranges += !(weight >= 0 && weight <= 1.0001f);
            (void)top;
        }
    }
    CHECK(illegal == 0 && own_hand_ruled_out == 0 && bad_ranges == 0);
    CHECK(searched_decisions > 20 && solved_hands > 15);
}

TEST(search_before_the_flop_that_could_not_run_is_not_played) {
    // The same hands three times: with no floor under a search's passes,
    // with a floor the searches reach, and with one they do not. Seat 0
    // searches before the flop after an odd raise; the others raise odd
    // amounts at random.
    ThreeFixture& f = three();
    const BetMenu menu = *BetMenu::parse("preflop 1: 1/2 1\npreflop 2+: allin\nflop 1: 1/2 1\nflop 2+: allin\n"
                                         "turn 1: 1\nturn 2+: allin\nriver 1: 1\nriver 2+: allin\n", nullptr);
    struct Seen {
        int searched = 0, starved = 0, blueprint = 0, dropped = 0, illegal = 0, bad_ranges = 0, searched_after_a_drop = 0;
    };
    const auto play = [&](int64_t floor) {
        SearchSettings settings;
        settings.multi_menu = &menu;
        settings.multi_passes = 300;
        settings.search_preflop = true;
        settings.preflop_min_passes = floor;
        Seen seen;
        Rng rng(91);
        for (int h = 0; h < 120; ++h) {
            Card cards[11];
            uint64_t used = 0;
            for (int i = 0; i < 11;) {
                const auto c = static_cast<Card>(rng.below(kNumCards));
                if (used >> c & 1) continue;
                used |= 1ull << c;
                cards[i++] = c;
            }
            const Card* board = cards + 6;
            SearchHand hand(*f.player, f.buckets, *f.file, settings, {2000, 2000, 2000});
            // Decisions and raises are drawn from separate streams, so that
            // the three runs see the same raises whatever seat 0 answers.
            Rng table(1000 + static_cast<uint64_t>(h), 5), own(2000 + static_cast<uint64_t>(h), 6);
            while (!hand.real().is_terminal() && hand.real().street() == 0) {
                const HandState& state = hand.real();
                Action action = Action::call();
                if (state.player_to_act() == 0) {
                    const int dropped_before = hand.starved();
                    action = hand.decide(cards, board, own);
                    const std::string& source = hand.last_policy().source;
                    const bool marked = source.size() > 15 && source.compare(source.size() - 15, 15, "_search_starved") == 0;
                    seen.searched += source == "multiway_search";
                    seen.starved += marked;
                    seen.blueprint += source == "blueprint" || source == "off_tree_fallback";
                    seen.searched_after_a_drop += dropped_before > 0 && (marked || source == "multiway_search");
                } else {
                    const int low = std::min(state.min_raise_to(), state.max_raise_to()), high = state.max_raise_to();
                    if (table.below(2) == 0 && high > state.bet_to() && state.raise_can_be_called()) {
                        const int top = std::min(high, low + 150);
                        action = Action::raise(low + static_cast<int>(table.below(static_cast<uint32_t>(top - low + 1))));
                    }
                }
                seen.illegal += !state.is_legal(action);
                if (!state.is_legal(action)) break;
                hand.observe(action, board, table);
            }
            seen.dropped += hand.starved();
            for (int p = 0; p < 3; ++p) {
                for (const float weight : hand.range(p)) seen.bad_ranges += !(weight >= 0 && weight <= 1.0001f);
            }
        }
        return seen;
    };
    const Seen free = play(0), reached = play(300), starved = play(1000);
    CHECK(free.illegal == 0 && reached.illegal == 0 && starved.illegal == 0);
    CHECK(free.bad_ranges == 0 && reached.bad_ranges == 0 && starved.bad_ranges == 0);
    // With no floor, or one the searches reach, every search is played.
    CHECK(free.searched > 15 && free.starved == 0 && free.dropped == 0);
    CHECK(reached.searched == free.searched && reached.starved == 0 && reached.dropped == 0 && reached.blueprint == free.blueprint);
    // Under the floor none is: the blueprint answers that decision and every
    // later one of the round, and the round is not searched again.
    CHECK(starved.searched == 0 && starved.starved > 15 && starved.dropped == starved.starved);
    CHECK(starved.searched_after_a_drop == 0);
}

TEST(adaptive_search_counts_what_a_slice_says_it_took) {
    AdaptiveBudget budget;
    budget.min_seconds = 0.5;
    budget.max_seconds = 8;
    // A solver that takes ten times what it is asked (its passes wait on the
    // disk): the search is over as soon as the clock is past the most it may
    // take, not when the times asked for add up to it.
    double asked = 0;
    int step = 0;
    const auto moving = [&](std::vector<double>& out) { out = step++ % 2 ? std::vector<double>{1, 0} : std::vector<double>{0, 1}; };
    AdaptiveResult result = adaptive_solve(budget, [&](double s) { asked += s; return 10 * s; }, moving);
    CHECK(!result.settled && result.slices == 2 && std::fabs(asked - 1.75) < 1e-9 && std::fabs(result.seconds - 17.5) < 1e-9);
    // A slice that says it took less than it was asked counts as asked, as one that says nothing does.
    asked = 0;
    result = adaptive_solve(budget, [&](double s) { asked += s; return 0.0; }, moving);
    CHECK(!result.settled && std::fabs(result.seconds - 8) < 1e-9 && std::fabs(asked - 8) < 1e-9);
}

// ---------- search with whole ranges for every player ----------

#include "search/vector_subgame.h"

TEST(vector_search_finds_the_textbook_bluffing_frequencies) {
    static SearchFixture f;
    const auto board = cards("2c 2d 7h 8s Kc");
    const auto nuts = cards("2h 2s"), air = cards("3h 4h"), catcher = cards("Ad Qd");
    const HandState root = checked_to(3, 3000, 1000);
    std::vector<Range> ranges(2);
    ranges[0].fill(0), ranges[1].fill(0);
    ranges[1][static_cast<size_t>(hole_pair_index(nuts[0], nuts[1]))] = 1;
    ranges[1][static_cast<size_t>(hole_pair_index(air[0], air[1]))] = 1;
    ranges[0][static_cast<size_t>(hole_pair_index(catcher[0], catcher[1]))] = 1;
    const BetMenu menu = *BetMenu::parse(kAllInMenu, nullptr);
    SearchOptions options;
    options.range_floor = 0;
    VectorSubgame game(root, board.data(), 5, menu, f.buckets, ranges, {}, options);
    game.solve(3000);
    std::vector<float> sigma;
    game.average_strategy(0, sigma);
    const size_t n = game.actions(0).size();
    CHECK(n == 2 && game.player(0) == 1);
    CHECK(sigma[static_cast<size_t>(hole_pair_index(nuts[0], nuts[1])) * n + 1] > 0.97f);
    CHECK(std::fabs(sigma[static_cast<size_t>(hole_pair_index(air[0], air[1])) * n + 1] - 0.5f) < 0.03f);
    const int facing = game.child_decision(0, 1);
    CHECK(facing > 0 && game.player(facing) == 0);
    game.average_strategy(facing, sigma);
    const size_t m = game.actions(facing).size();
    CHECK(std::fabs(sigma[static_cast<size_t>(hole_pair_index(catcher[0], catcher[1])) * m + 1] - 0.5f) < 0.03f);
    // Nothing is created or destroyed: the two players' values cancel.
    const std::vector<double> values = game.root_values(1);
    CHECK(std::fabs(values[0] + values[1]) < 1e-3 * (std::fabs(values[0]) + 1));
}

TEST(vector_search_three_players_chips_are_conserved_and_the_nuts_bet) {
    ThreeFixture& f = three();
    HandState root(f.game);
    root.apply(Action::raise(300));
    root.apply(Action::call());
    root.apply(Action::call());
    while (root.street() < 3) root.apply(Action::call());
    const auto board = cards("2c 2d 7h 8s Kc");
    const BetMenu menu = *BetMenu::parse("preflop 1+: allin\nflop 1+: allin\nturn 1+: allin\nriver 1: 1 allin\nriver 2+: allin\n", nullptr);

    // Ranges that share no cards, with ties in them (two players hold the
    // same straight; two hold ace high): the three values must cancel, at the
    // start and after solving.
    std::vector<Range> ranges(3);
    for (Range& r : ranges) r.fill(0);
    const char* hands[3][3] = {{"2h 2s", "9h Th", "Ah 3h"}, {"7c 7d", "9s Ts", "As 4s"}, {"Kd Kh", "Jc Qc", "5d 6d"}};
    for (int seat = 0; seat < 3; ++seat) {
        for (const char* text : hands[seat]) {
            const auto c = cards(text);
            ranges[static_cast<size_t>(seat)][static_cast<size_t>(hole_pair_index(c[0], c[1]))] = 1.0f + static_cast<float>(seat);
        }
    }
    SearchOptions exact;
    exact.range_floor = 0;
    VectorSubgame small(root, board.data(), 5, menu, f.buckets, ranges, {}, exact);
    std::vector<double> values = small.root_values(1);
    CHECK(std::fabs(values[0] + values[1] + values[2]) < 1e-3 * (std::fabs(values[0]) + std::fabs(values[1]) + std::fabs(values[2]) + 1));
    small.solve(200);
    values = small.root_values(1);
    CHECK(std::fabs(values[0] + values[1] + values[2]) < 1e-3 * (std::fabs(values[0]) + std::fabs(values[1]) + std::fabs(values[2]) + 1));

    // Whole ranges: last to act with the nuts, checked to, it bets; facing an all-in, it calls.
    const auto nuts = cards("2h 2s");
    const int nut_pair = hole_pair_index(nuts[0], nuts[1]);
    std::vector<Range> wide(3, uniform());
    SearchOptions options;
    VectorSubgame game(root, board.data(), 5, menu, f.buckets, wide, {}, options);
    game.solve(150);
    int node = game.child_decision(game.child_decision(0, 0), 0);
    CHECK(game.player(node) == 2);
    double sigma[16];
    game.current_strategy(node, nut_pair, sigma);
    CHECK(sigma[0] < 0.05);
    std::vector<float> average;
    game.average_strategy(node, average);
    CHECK(average[static_cast<size_t>(nut_pair) * game.actions(node).size()] < 0.1f);
    const int shove = static_cast<int>(game.actions(0).size()) - 1;
    const int facing = game.child_decision(game.child_decision(0, shove), 0);
    CHECK(facing > 0 && game.player(facing) == 2 && game.actions(facing)[0].type == ActionType::Fold);
    game.current_strategy(facing, nut_pair, sigma);
    CHECK(sigma[0] < 0.02);
}

TEST(vector_search_from_the_flop_runs_to_the_end_with_buckets) {
    // Two players on the flop: turn and river cards are sampled and the later
    // rounds use buckets. The strategies must be proper, and a set on a dry
    // board must not fold to a bet.
    static SearchFixture f;
    GameConfig game;
    game.num_players = 2;
    game.starting_stack = 2000;
    HandState root(game);
    root.apply(Action::raise(300));
    root.apply(Action::call());
    CHECK(root.street() == 1);
    const auto board = cards("Qs 9d 4c");
    const auto held = cards("Qd Qh");
    const int set = hole_pair_index(held[0], held[1]);
    std::vector<Range> ranges(2, uniform());
    const BetMenu menu = *BetMenu::parse("preflop 1+: allin\nflop 1: 1\nflop 2+: allin\nturn 1: 1\nturn 2+: allin\nriver 1: 1\nriver 2+: allin\n", nullptr);
    SearchOptions options;
    options.threads = 2;
    VectorSubgame solved(root, board.data(), 3, menu, f.buckets, ranges, {}, options);
    CHECK(solved.num_decisions() > 20);
    solved.solve(120);
    const int bet = solved.child_decision(0, 1);
    CHECK(bet > 0 && solved.actions(bet)[0].type == ActionType::Fold);
    double sigma[16];
    solved.current_strategy(bet, set, sigma);
    CHECK(sigma[0] < 0.05);
    std::vector<float> average;
    solved.average_strategy(0, average);
    const size_t n = solved.actions(0).size();
    int bad = 0;
    for (int h = 0; h < kNumHoleCardPairs; ++h) {
        float sum = 0;
        for (size_t a = 0; a < n; ++a) sum += average[static_cast<size_t>(h) * n + a];
        bad += std::fabs(sum - 1) > 1e-4f;
    }
    CHECK(bad == 0);
}

TEST(subgame_buckets_follow_strength_and_tell_draws_from_made_hands) {
    const auto board = cards("Qs 9d 4c");
    const std::vector<Range> ranges(2, uniform());
    const SubgameBuckets buckets(board.data(), 3, ranges, 100, 2);
    CHECK(buckets.num_buckets(3) == 100 && buckets.num_buckets(2) > 50 && buckets.num_buckets(2) <= 100);
    // On a finished board a set beats a pair beats nothing, and their buckets say so.
    const auto run = cards("Qs 9d 4c 2h 7s");
    const auto pair_of = [](std::string_view text) { const auto c = cards(text); return hole_pair_index(c[0], c[1]); };
    const int set = buckets.bucket(3, pair_of("Qd Qh"), run.data());
    const int pair = buckets.bucket(3, pair_of("Ah 9h"), run.data());
    const int nothing = buckets.bucket(3, pair_of("3h 5d"), run.data());
    CHECK(set > pair && pair > nothing && set >= 95);
    // The order of the last two cards does not matter.
    const auto other = cards("Qs 9d 4c 7s 2h");
    CHECK(buckets.bucket(3, pair_of("Ah 9h"), other.data()) == pair);
    // Every bucket is in range, on every turn card and for every hand.
    int out_of_range = 0;
    std::vector<int> used(static_cast<size_t>(buckets.num_buckets(2)), 0);
    for (int t = 0; t < kNumCards; ++t) {
        if (t == board[0] || t == board[1] || t == board[2]) continue;
        Card full[5] = {board[0], board[1], board[2], static_cast<Card>(t), 0};
        for (int h = 0; h < kNumHoleCardPairs; ++h) {
            const int b = buckets.bucket(2, h, full);
            out_of_range += b < 0 || b >= buckets.num_buckets(2);
            if (b >= 0 && b < buckets.num_buckets(2)) ++used[static_cast<size_t>(b)];
        }
    }
    int empty = 0;
    for (const int count : used) empty += count == 0;
    CHECK(out_of_range == 0 && empty < buckets.num_buckets(2) / 4);
    // On the turn, a flush draw and a made hand of similar average strength land apart.
    const auto turn = cards("Qs 9d 4c 2s Ah");
    CHECK(buckets.bucket(2, pair_of("Ks Js"), turn.data()) != buckets.bucket(2, pair_of("9h 8h"), turn.data()));
    // From the turn there is only the river to bucket.
    const SubgameBuckets later(turn.data(), 4, ranges, 100);
    const auto finished = cards("Qs 9d 4c 2s 7h");
    CHECK(later.root_street() == 2 && later.bucket(3, pair_of("Qd Qh"), finished.data()) >= 95);
    CHECK(later.bucket(3, pair_of("3h 5d"), finished.data()) < 30);
}

// ---------- how long a search thinks ----------

#include "search/adaptive.h"

TEST(adaptive_search_stops_when_the_answer_settles_and_never_runs_over) {
    AdaptiveBudget budget;
    budget.min_seconds = 0.5;
    budget.max_seconds = 8;
    budget.stable_within = 0.03;
    // An answer that never moves: the minimum, then two slices that agree.
    double asked = 0;
    int reads = 0;
    AdaptiveResult result = adaptive_solve(budget, [&](double s) { asked += s; },
                                           [&](std::vector<double>& out) { out = {0.25, 0.75}; ++reads; });
    CHECK(result.settled && result.slices == 3 && std::fabs(result.seconds - (0.5 + 0.125 + 0.15625)) < 1e-9);
    CHECK(std::fabs(asked - result.seconds) < 1e-9 && reads == 3);

    // An answer that keeps moving: runs to the most it may take, exactly, and says so.
    asked = 0;
    int step = 0;
    result = adaptive_solve(budget, [&](double s) { asked += s; },
                            [&](std::vector<double>& out) { out = step++ % 2 ? std::vector<double>{1, 0} : std::vector<double>{0, 1}; });
    CHECK(!result.settled && std::fabs(result.seconds - 8) < 1e-9 && std::fabs(asked - 8) < 1e-9);

    // One that settles after a while stops soon after.
    step = 0;
    result = adaptive_solve(budget, [&](double) {},
                            [&](std::vector<double>& out) { const double p = step < 3 ? 0.2 * step : 0.6; ++step; out = {p, 1 - p}; });
    CHECK(result.settled && result.slices == 6 && result.seconds < 8);

    // A minimum above the maximum is cut to it; a change in the number of actions counts as movement.
    budget.min_seconds = 20;
    result = adaptive_solve(budget, [&](double) {}, [&](std::vector<double>& out) { out = {1.0}; });
    CHECK(result.slices == 1 && std::fabs(result.seconds - 8) < 1e-9 && !result.settled);
}

TEST(search_hand_thinks_for_less_on_a_settled_answer) {
    // The river, heads-up, exact solver. Holding the nuts and facing an
    // all-in there is nothing to weigh: adaptive search stops well short of
    // the most it may take, fixed search uses all of it.
    static SearchFixture f;
    SearchSettings settings = f.settings;
    settings.first_street = 3;
    settings.river_seconds = 0.6;
    settings.threads = 1;
    settings.adaptive = true;
    settings.min_seconds = 0.05;
    settings.big_pot_bb = 0;
    const auto board = cards("2c 2d 7h 8s Kc");
    const auto nuts = cards("2h 2s");
    Rng rng(3);
    double took[2] = {0, 0};
    for (int fixed = 0; fixed < 2; ++fixed) {
        settings.adaptive = fixed == 0;
        SearchHand hand(*f.player, f.buckets, *f.file, settings, {2000, 2000});
        hand.observe(Action::raise(300), board.data(), rng);
        hand.observe(Action::call(), board.data(), rng);
        while (hand.real().street() < 3) hand.observe(Action::call(), board.data(), rng);
        hand.observe(Action::raise(hand.real().max_raise_to()), board.data(), rng);
        const Action answer = hand.decide(nuts.data(), board.data(), rng);
        CHECK(answer.type == ActionType::Call && hand.solves() == 1);
        took[fixed] = hand.solve_seconds();
        if (fixed == 0) CHECK(hand.settled() == 1 && hand.timed_out() == 0);
    }
    CHECK(took[0] < 0.45 && took[1] >= 0.6);
}

TEST(search_hand_stops_a_river_search_once_its_solution_is_good_enough) {
    // Two players on the river, first to act: with a quality to reach, the
    // search stops when a best response gains less than that share of the
    // pot, well inside its time; asked for a quality it cannot reach, it
    // stops at the time limit and says it did not get there.
    static SearchFixture f;
    SearchSettings settings = f.settings;
    settings.first_street = 3;
    settings.river_seconds = 0.5;
    settings.threads = 1;
    settings.adaptive = true;
    settings.adaptive_max_seconds = 3;
    const auto board = cards("2c 2d 7h 8s Kc");
    const auto held = cards("Ad Qd");
    Rng rng(3);
    for (int impossible = 0; impossible < 2; ++impossible) {
        settings.exploitable_below = impossible ? 1e-12 : 0.001;
        if (impossible) settings.adaptive_max_seconds = 0.4;
        SearchHand hand(*f.player, f.buckets, *f.file, settings, {2000, 2000});
        hand.observe(Action::raise(300), board.data(), rng);
        hand.observe(Action::call(), board.data(), rng);
        while (hand.real().street() < 3) hand.observe(Action::call(), board.data(), rng);
        hand.decide(held.data(), board.data(), rng);
        CHECK(hand.solves() == 1);
        if (impossible) CHECK(hand.timed_out() == 1 && hand.solve_seconds() >= 0.4 && hand.solve_seconds() < 1.0);
        else CHECK(hand.settled() == 1 && hand.solve_seconds() < 2.0);
    }
}

TEST(multi_search_learns_the_answer_to_an_action_it_rarely_makes) {
    // The textbook spot again, entered after the bet: the bettor holds the
    // nuts or nothing and the caller a hand that beats only a bluff. The
    // caller's decision sits behind an action; passes that start at the
    // decision keep it visited, and the known answer (call half the time)
    // comes out there as it does when the spot is solved from the top.
    static SearchFixture f;
    const auto board = cards("2c 2d 7h 8s Kc");
    const auto nuts = cards("2h 2s"), air = cards("3h 4h"), catcher = cards("Ad Qd");
    const HandState root = checked_to(3, 3000, 1000);
    std::vector<Range> ranges(2);
    ranges[0].fill(0), ranges[1].fill(0);
    ranges[1][static_cast<size_t>(hole_pair_index(nuts[0], nuts[1]))] = 1;
    ranges[1][static_cast<size_t>(hole_pair_index(air[0], air[1]))] = 1;
    ranges[0][static_cast<size_t>(hole_pair_index(catcher[0], catcher[1]))] = 1;
    const BetMenu menu = *BetMenu::parse(kAllInMenu, nullptr);
    MultiSubgame::Options options;
    options.range_floor = 0;
    options.hero = 0;
    options.hero_pair = hole_pair_index(catcher[0], catcher[1]);
    const Action shove = Action::raise(root.max_raise_to());
    MultiSubgame game(root, board.data(), 5, menu, *f.player, ranges, {shove}, options);
    CHECK(game.path_node() > 0 && game.player(game.path_node()) == 0);
    game.solve(200000);
    std::vector<float> sigma;
    game.average_strategy(game.path_node(), sigma);
    const size_t n = game.actions(game.path_node()).size();
    CHECK(n == 2 && std::fabs(sigma[static_cast<size_t>(options.hero_pair) * n + 1] - 0.5f) < 0.06f);
    game.average_strategy(0, sigma);
    CHECK(sigma[static_cast<size_t>(hole_pair_index(nuts[0], nuts[1])) * 2 + 1] > 0.95f);
    CHECK(std::fabs(sigma[static_cast<size_t>(hole_pair_index(air[0], air[1])) * 2 + 1] - 0.5f) < 0.06f);
}

TEST(search_hand_keeps_to_a_callers_limits_and_never_thinks_less_than_its_own_setting) {
    // The river, the nuts facing an all-in: the answer settles at once. With
    // a caller's limits the search still runs for the engine's own time (so
    // play is never weaker than without limits), stops well short of the
    // usual limit, and leaves the time bank alone.
    static SearchFixture f;
    SearchSettings settings = f.settings;
    settings.first_street = 3;
    settings.river_seconds = 0.2;
    settings.threads = 1;
    settings.budget_margin = 0.02;
    const auto board = cards("2c 2d 7h 8s Kc");
    const auto nuts = cards("2h 2s");
    Rng rng(3);
    SearchHand hand(*f.player, f.buckets, *f.file, settings, {2000, 2000});
    hand.observe(Action::raise(300), board.data(), rng);
    hand.observe(Action::call(), board.data(), rng);
    while (hand.real().street() < 3) hand.observe(Action::call(), board.data(), rng);
    hand.observe(Action::raise(hand.real().max_raise_to()), board.data(), rng);
    ThinkBudget budget;
    budget.least = 0.05, budget.usual = 1.5, budget.bank = 4.0;
    budget.started = std::chrono::steady_clock::now();
    hand.set_budget(budget);
    const auto began = std::chrono::steady_clock::now();
    const Action answer = hand.decide(nuts.data(), board.data(), rng);
    const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
    const ThinkReport report = hand.last_think();
    CHECK(answer.type == ActionType::Call && report.searched && report.settled && !report.used_bank);
    CHECK(took >= 0.2 && took < 1.2);
    // A decision that is not searched reports as much and takes no time.
    SearchHand early(*f.player, f.buckets, *f.file, settings, {2000, 2000});
    early.set_budget(budget);
    early.decide(nuts.data(), nullptr, rng);
    CHECK(!early.last_think().searched);
}

TEST(turn_solve_takes_the_whole_of_a_callers_limit) {
    // The turn's exact solver runs to the caller's usual limit: its solution
    // goes on improving after the hand held looks settled (docs/how-it-works.md,
    // "How long a turn solve needs"). The engine's own time here is a
    // fiftieth of a second, and the hand is the nuts, settled at once.
    static SearchFixture f;
    SearchSettings settings = f.settings;
    settings.threads = 1;
    settings.budget_margin = 0.02;
    const auto board = cards("2c 2d 7h 8s Kc");
    const auto nuts = cards("2h 2s");
    Rng rng(3);
    SearchHand hand(*f.player, f.buckets, *f.file, settings, {2000, 2000});
    hand.observe(Action::raise(300), board.data(), rng);
    hand.observe(Action::call(), board.data(), rng);
    while (hand.real().street() < 2) hand.observe(Action::call(), board.data(), rng);
    ThinkBudget budget;
    budget.usual = 0.5, budget.bank = 0.5;
    budget.started = std::chrono::steady_clock::now();
    hand.set_budget(budget);
    const auto began = std::chrono::steady_clock::now();
    hand.decide(nuts.data(), board.data(), rng);
    const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
    CHECK(hand.last_think().searched && !hand.last_think().used_bank);
    CHECK(took >= 0.42 && took < 0.8);
}

TEST(search_that_starts_late_still_runs_for_part_of_its_own_time) {
    // A request whose time had gone before the search began (the strategy
    // was still on the disk) used to get a twentieth of a second, whatever
    // the engine's own time. It gets a third of that time: here 0.1 s of 0.3.
    static SearchFixture f;
    SearchSettings settings = f.settings;
    settings.first_street = 3;
    settings.river_seconds = 0.3;
    settings.threads = 1;
    settings.budget_margin = 0.02;
    const auto board = cards("2c 2d 7h 8s Kc");
    const auto nuts = cards("2h 2s");
    Rng rng(3);
    SearchHand hand(*f.player, f.buckets, *f.file, settings, {2000, 2000});
    hand.observe(Action::raise(300), board.data(), rng);
    hand.observe(Action::call(), board.data(), rng);
    while (hand.real().street() < 3) hand.observe(Action::call(), board.data(), rng);
    hand.observe(Action::raise(hand.real().max_raise_to()), board.data(), rng);
    ThinkBudget budget;
    budget.usual = 1.5, budget.bank = 1.5;
    budget.started = std::chrono::steady_clock::now() - std::chrono::seconds(10);
    hand.set_budget(budget);
    const auto began = std::chrono::steady_clock::now();
    const Action answer = hand.decide(nuts.data(), board.data(), rng);
    const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
    CHECK(answer.type == ActionType::Call && hand.last_think().searched && !hand.last_think().used_bank);
    CHECK(took >= 0.09 && took < 0.28);
}

TEST(search_hand_plays_the_same_action_when_a_decision_is_asked_again) {
    // A client asks for a decision again when the answer is slow. With the
    // same draw the second answer is the first, and nothing is solved twice.
    static SearchFixture f;
    SearchSettings settings = f.settings;
    settings.threads = 1;
    const auto board = cards("2c 9d 7h 8s Kc");
    Rng deal(41);
    int asked = 0, differed = 0, solved_again = 0, mixed = 0;
    for (int h = 0; h < 40; ++h) {
        // Any two cards not on the board.
        std::array<Card, 2> hole{};
        for (;;) {
            hole[0] = static_cast<Card>(deal.below(kNumCards)), hole[1] = static_cast<Card>(deal.below(kNumCards));
            bool clear = hole[0] != hole[1];
            for (const Card b : board) clear = clear && hole[0] != b && hole[1] != b;
            if (clear) break;
        }
        Rng rng(1000 + static_cast<uint64_t>(h));
        SearchHand hand(*f.player, f.buckets, *f.file, settings, {2000, 2000});
        hand.observe(Action::raise(300), board.data(), rng);
        hand.observe(Action::call(), board.data(), rng);
        while (hand.real().street() < 2) hand.observe(Action::call(), board.data(), rng);
        Rng first(77, static_cast<uint64_t>(h)), second(77, static_cast<uint64_t>(h));
        const Action a = hand.decide(hole.data(), board.data(), first);
        const int solves = hand.solves();
        int likely = 0;
        for (const auto& entry : hand.last_policy().actions) likely += entry.probability > 0.05;
        mixed += likely > 1;
        const Action b = hand.decide(hole.data(), board.data(), second);
        ++asked;
        differed += a.type != b.type || a.raise_to != b.raise_to;
        solved_again += hand.solves() != solves;
    }
    CHECK(asked == 40 && differed == 0 && solved_again == 0);
    CHECK(mixed > 3);  // some of these decisions really are mixed, so the draw matters
}
