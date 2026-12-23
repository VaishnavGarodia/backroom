#include <cmath>
#include <set>
#include <string>

#include "abstract_holdem.h"
#include "agents/remote.h"
#include "blueprint/trainer.h"
#include "player/player.h"
#include "search/search_hand.h"
#include "table/json.h"
#include "test.h"

using namespace poker;

namespace {
struct TraceFixture {
    GameConfig game{6, 600, 50, 100};
    BetMenu menu = *BetMenu::parse("preflop 1+: allin\nflop 1+: allin\nturn 1+: allin\nriver 1+: allin\n", nullptr);
    TestBuckets buckets;
    std::optional<BlueprintFile> file;
    TraceFixture() {
        BlueprintTrainer trainer(game, menu, buckets, MccfrConfig::plain(), 77, 1);
        trainer.run(100);
        std::string error;
        export_blueprint(BlueprintPolicy{&trainer, nullptr}, testing::scratch("policy-trace.blueprint"), &error);
        const int counts[4] = {5, 4, 4, 4};
        auto opened = BlueprintFile::open(testing::scratch("policy-trace.blueprint"), game, menu, counts, &error);
        if (opened) file.emplace(std::move(*opened));
    }
};
TraceFixture& fixture() { static TraceFixture value; return value; }

void valid_trace(const PolicyTrace& trace, Action selected, const HandState& state) {
    CHECK(!trace.source.empty() && !trace.actions.empty());
    CHECK(same_policy_action(selected, trace.selected));
    double sum = 0, selected_probability = 0;
    std::set<std::string> unique;
    for (const PolicyAction& option : trace.actions) {
        CHECK(std::isfinite(option.probability) && option.probability >= 0 && option.probability <= 1);
        CHECK(state.is_legal(option.action));
        CHECK(unique.insert(action_to_text(option.action)).second);
        sum += option.probability;
        if (same_policy_action(option.action, selected)) selected_probability += option.probability;
    }
    CHECK(std::fabs(sum - 1) < 1e-12 && selected_probability > 0);
}
}

TEST(policy_trace_aggregates_mapped_actions_and_retains_sampler_residual) {
    const std::vector<Action> choices = {Action::fold(), Action::call(), Action::call(), Action::raise(400)};
    const double sigma[] = {.1, .2, .3, .39999999};
    const auto trace = sampled_policy("blueprint", choices, sigma, Action::call());
    CHECK(trace.actions.size() == 3);
    CHECK(trace.actions[0].probability == .1);
    CHECK(trace.actions[1].probability == .5);
    CHECK(std::fabs(trace.actions[2].probability - .4) < 1e-12);
    PolicyCapture capture;
    capture.set(trace);
    PolicyCapture simulation_copy = capture;
    CHECK(simulation_copy.get().actions.empty());
    CHECK(capture.get().actions.size() == 3);
    JsonWriter json;
    json.begin_object().key("probability").value_precise(1.0 / 7).end_object();
    CHECK(std::fabs(std::stod(json_field(json.str(), "probability")) - 1.0 / 7) < 1e-16);
}

TEST(policy_trace_real_actions_are_legal_through_projected_and_off_tree_hands) {
    auto& f = fixture();
    CHECK(f.file.has_value());
    const Card hole[2] = {0, 5}, board[5] = {8, 13, 18, 23, 28};
    Rng rng(129447);
    int seen[4] = {}, fallback = 0, decisions = 0;
    for (int n = 2; n <= 6; ++n) {
        GameConfig game = f.game;
        game.num_players = n;
        BlueprintPlayer player(f.game, game, f.menu, f.buckets, *f.file);
        for (int trial = 0; trial < 80; ++trial) {
            std::vector<int> stacks(static_cast<size_t>(n));
            for (int& stack : stacks) stack = 150 + static_cast<int>(rng.below(1051));
            auto hand = player.new_hand(stacks);
            while (!hand.real().is_terminal()) {
                const Action selected = hand.decide(hole, board, rng);
                const PolicyTrace& trace = hand.last_policy();
                valid_trace(trace, selected, hand.real());
                ++seen[hand.real().street()];
                ++decisions;
                fallback += trace.source == "off_tree_fallback";
                if (trace.source == "off_tree_fallback") CHECK(trace.actions.size() == 1 && trace.actions[0].probability == 1);
                // Feed both the sampled choice and independent legal opponents'
                // actions, so traces cannot merely describe pending own choices.
                const Action taken = trial % 3 ? selected : Action::call();
                hand.observe(taken, rng);
            }
        }
    }
    CHECK(decisions > 1500 && fallback > 0);
    for (int street = 0; street < 4; ++street) CHECK(seen[street] > 0);
}

TEST(policy_trace_exact_search_matches_the_solution_for_the_actual_hole_cards) {
    auto& f = fixture();
    GameConfig table = f.game;
    table.num_players = 2;
    BlueprintPlayer player(f.game, table, f.menu, f.buckets, *f.file);
    const Card hole[2] = {0, 5}, board[5] = {8, 13, 18, 23, 28};
    Rng rng(1934);
    for (int street : {2, 3}) {
        SearchSettings settings;
        settings.first_street = street;
        settings.turn_menu = settings.river_menu = &f.menu;
        settings.turn_iterations = settings.river_iterations = 3;
        settings.threads = 1;
        SearchHand hand(player, f.buckets, *f.file, settings, {600, 600});
        while (hand.real().street() < street) hand.observe(Action::call(), board, rng);
        const Action selected = hand.decide(hole, board, rng);
        valid_trace(hand.last_policy(), selected, hand.real());
        CHECK(hand.last_policy().source == (street == 2 ? "turn_search" : "river_search"));
        const int solves = hand.solves();
        std::vector<Action> actions;
        std::vector<float> probability;
        CHECK(hand.strategy(board, actions, probability));
        CHECK(hand.solves() == solves); // inspection never re-solves or re-samples
        double actual[16];
        const size_t pair = static_cast<size_t>(hole_pair_index(hole[0], hole[1]));
        for (size_t a = 0; a < actions.size(); ++a) actual[a] = probability[pair * actions.size() + a];
        const auto expected = sampled_policy(hand.last_policy().source, actions, actual, selected);
        CHECK(hand.last_policy().actions.size() == expected.actions.size());
        for (size_t a = 0; a < expected.actions.size(); ++a) {
            CHECK(same_policy_action(hand.last_policy().actions[a].action, expected.actions[a].action));
            CHECK(hand.last_policy().actions[a].probability == expected.actions[a].probability);
        }
    }
}

TEST(rules_player_knows_a_made_hand_on_the_flop) {
    // Made-up hands. The hand evaluator needs five board cards, so the
    // rule-based player has to count a shorter board by itself.
    DecisionService service("engines", "players");
    const std::string table = "\"position\":5,\"players\":6,\"small_blind\":50,\"big_blind\":100,\"stack\":10000,"
        "\"stacks\":\"10000 10000 10000 10000 10000 10000\",";
    const std::string flop = table + "\"board\":\"9s 9h Kd\",\"history\":\"r250 f c c f f r600 f\"}";
    const std::string two_pair = service.answer("{\"player\":\"rules\",\"hole\":\"Kc 5c\"," + flop);
    CHECK(json_field(two_pair, "error").empty());
    CHECK(json_field(two_pair, "action")[0] == 'r');
    // Nothing but the board's own pair folds to the bet.
    CHECK(json_field(service.answer("{\"player\":\"rules\",\"hole\":\"5c 6c\"," + flop), "action") == "f");
    // And on the turn.
    const std::string turn = table + "\"board\":\"9s 9h Kd 4s\",\"history\":\"r250 f c c f f c c c r600 f\"}";
    CHECK(json_field(service.answer("{\"player\":\"rules\",\"hole\":\"9c Qc\"," + turn), "action")[0] == 'r');
}

TEST(policy_trace_wire_carries_deterministic_rules_without_changing_action) {
    DecisionService service("engines", "players");
    const std::string request = "{\"player\":\"rules\",\"position\":0,\"players\":2,\"small_blind\":50,\"big_blind\":100,"
        "\"stack\":10000,\"stacks\":\"10000 10000\",\"hole\":\"As Ad\",\"board\":\"\",\"history\":\"\"}";
    const std::string response = service.answer(request);
    CHECK(json_field(response, "action") == "r300");
    CHECK(response.find("\"policy\":{\"source\":\"rules\",\"selected\":\"r300\",\"actions\":[{\"action\":\"r300\",\"probability\":1}]") != std::string::npos);
    CHECK(json_field(response, "action_corrected") == "false");
    CHECK(json_field(response, "error").empty());
}
