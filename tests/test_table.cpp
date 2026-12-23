#include <cmath>
#include <fstream>
#include <numeric>

#include "agents/players.h"
#include "table/json.h"
#include "table/table.h"
#include "test.h"

using namespace poker;

namespace {

struct Seats {
    std::vector<std::unique_ptr<SeatPlayer>> owned;
    std::vector<SeatPlayer*> players;
    Seats(std::initializer_list<const char*> kinds) {
        uint64_t seed = 1;
        for (const char* kind : kinds) {
            owned.push_back(make_simple_player(kind, seed++));
            players.push_back(owned.back().get());
        }
    }
};

// Asks for an action that is never legal, to check the table's correction.
class BrokenPlayer : public SeatPlayer {
public:
    std::string name() const override { return "broken"; }
    Action decide(const DecisionRequest& request) override {
        return request.history.size() % 2 ? Action::raise(1) : Action::raise(1 << 30);
    }
};

}  // namespace

TEST(table_positions_follow_the_button) {
    // Three seats: the small blind is the seat after the button.
    Seats three{"call", "call", "call"};
    Table table(TableConfig{}, three.players, 1);
    HandRecord first = table.play_hand();
    CHECK(first.button_seat == 0 && (first.seat_of_position == std::vector<int>{1, 2, 0}));
    HandRecord second = table.play_hand();
    CHECK(second.button_seat == 1 && (second.seat_of_position == std::vector<int>{2, 0, 1}));
    // Two seats: the button is the small blind and acts first before the flop.
    Seats two{"call", "call"};
    Table heads_up(TableConfig{}, two.players, 1);
    const HandRecord hu = heads_up.play_hand();
    CHECK(hu.button_seat == 0 && (hu.seat_of_position == std::vector<int>{0, 1}));
    CHECK(hu.actions.front().position == 0 && hu.actions.front().kind == "call");
    CHECK((heads_up.play_hand().seat_of_position == std::vector<int>{1, 0}));
}

TEST(table_chips_are_conserved_and_hands_replay_at_every_size) {
    for (int seats = 2; seats <= 9; ++seats) {
        std::vector<std::unique_ptr<SeatPlayer>> owned;
        std::vector<SeatPlayer*> players;
        for (int s = 0; s < seats; ++s) {
            owned.push_back(make_simple_player(s % 3 == 0 ? "random" : s % 3 == 1 ? "rules" : "call", 100 + static_cast<uint64_t>(s)));
            players.push_back(owned.back().get());
        }
        TableConfig config;
        Table table(config, players, static_cast<uint64_t>(seats));
        int bad = 0;
        for (int h = 0; h < 3000; ++h) {
            const HandRecord record = table.play_hand();
            bad += !Table::verify(record, config);
            if (record.actions.empty()) {
                GameConfig game{seats, config.starting_stack, config.small_blind, config.big_blind};
                const HandState initial(game, record.stacks);
                bad += !initial.is_terminal() || !initial.is_showdown();
                bad += !record.showdown || record.board_cards_shown != 5;
            }
            // Every chip is somewhere: stacks plus nothing in play equals buy-ins.
            long chips = 0, bought = 0;
            for (int s = 0; s < seats; ++s) chips += table.stack(s), bought += (1 + table.rebuys(s)) * static_cast<long>(config.starting_stack);
            bad += chips != bought;
        }
        CHECK(bad == 0);
        CHECK(table.corrections() == 0);
    }
}

TEST(table_runs_out_the_board_when_blinds_finish_betting) {
    struct Listener : TableListener {
        std::vector<int> streets, cards;
        int actions = 0;
        void street_dealt(const HandRecord& record, int street, const HandState&) override {
            streets.push_back(street);
            cards.push_back(record.board_cards_shown);
        }
        void action_taken(const HandRecord&, const RecordedAction&, const HandState&) override { ++actions; }
    } listener;
    Seats seats{"call", "call"};
    TableConfig config;
    config.starting_stack = 25;
    Table table(config, seats.players, 2);
    const HandRecord record = table.play_hand(&listener);
    CHECK(record.actions.empty() && listener.actions == 0);
    CHECK(record.showdown && record.board_cards_shown == 5);
    CHECK((listener.streets == std::vector<int>{1, 2, 3}));
    CHECK((listener.cards == std::vector<int>{3, 4, 5}));
    CHECK(Table::verify(record, config));
    CHECK(table.stack(0) + table.stack(1) == 50);
}

TEST(table_resets_stacks_when_asked) {
    Seats two{"random", "call"};
    TableConfig config;
    config.carry_stacks = false;
    Table table(config, two.players, 3);
    int wrong = 0;
    for (int h = 0; h < 500; ++h) {
        const HandRecord record = table.play_hand();
        wrong += record.stacks != std::vector<int>{10000, 10000};
    }
    CHECK(wrong == 0 && table.rebuys(0) == 0 && table.rebuys(1) == 0);
}

TEST(table_carries_stacks_and_rebuys_a_broke_seat) {
    Seats two{"random", "call"};
    Table table(TableConfig{}, two.players, 3);
    bool uneven = false;
    for (int h = 0; h < 2000; ++h) {
        const HandRecord record = table.play_hand();
        uneven = uneven || record.stacks[0] != record.stacks[1];
        CHECK(record.stacks[0] > 0 && record.stacks[1] > 0);
    }
    CHECK(uneven);
    CHECK(table.rebuys(0) + table.rebuys(1) > 0);
}

TEST(table_replaces_an_illegal_answer_with_a_legal_one) {
    BrokenPlayer broken;
    auto caller = make_simple_player("call", 1);
    Table table(TableConfig{}, {&broken, caller.get()}, 5);
    int bad = 0;
    for (int h = 0; h < 300; ++h) bad += !Table::verify(table.play_hand(), TableConfig{});
    CHECK(bad == 0 && table.corrections() > 300);
}

TEST(routing_player_falls_back_when_no_engine_fits) {
    // No routes at all: every decision goes to the fallback.
    RoutingPlayer player("nobody", {}, make_simple_player("call", 1));
    auto other = make_simple_player("call", 2);
    Table table(TableConfig{}, {&player, other.get()}, 1);
    const HandRecord record = table.play_hand();
    CHECK(player.fallback_decisions() > 0 && record.actions.front().engine == "fallback:call");
}

TEST(routing_by_stack_depth) {
    // The depth is what the seat can win or lose: its own stack, or the
    // largest other stack when that is smaller. In big blinds.
    DecisionRequest request;
    request.game.num_players = 3;
    request.game.big_blind = 100;
    request.stacks = {20000, 4000, 9000};
    request.position = 0;
    CHECK(RoutingPlayer::stack_depth(request) == 90);
    request.position = 1;
    CHECK(RoutingPlayer::stack_depth(request) == 40);
    request.position = 2;
    CHECK(RoutingPlayer::stack_depth(request) == 90);

    // A range takes its low end and stops short of its high end.
    RoutingPlayer::Route shallow, deep, any;
    shallow.min_players = shallow.max_players = deep.min_players = deep.max_players = 5;
    shallow.max_stack = 70, deep.min_stack = 70;
    any.min_players = 2, any.max_players = 9;
    CHECK(shallow.fits(5, 0) && shallow.fits(5, 69.99) && !shallow.fits(5, 70) && !shallow.fits(6, 50));
    CHECK(!deep.fits(5, 69.99) && deep.fits(5, 70) && deep.fits(5, 5000));
    CHECK(any.fits(2, 1) && any.fits(9, 100000));

    // A badly written range is refused before any engine is loaded.
    EngineStore engines("build/no-engines-here");
    const auto refused = [&](const std::string& line) {
        const std::string file = testing::scratch("bad-route.txt");
        const std::string name = file.substr(file.find('/') + 1, file.rfind('.') - file.find('/') - 1);
        std::ofstream(file) << line << "\n";
        std::string error;
        return !make_player(name, engines, "build", 1, &error) && error.find("stack") != std::string::npos;
    };
    CHECK(refused("route 5 some-engine stack 70"));
    CHECK(refused("route 5 some-engine stack 100-50"));
    CHECK(refused("route 5 some-engine stack ten-"));
    CHECK(refused("route 5 some-engine deep 70-"));
    CHECK(refused("engine some-engine stack"));
}

TEST(json_writer_and_reader) {
    JsonWriter w;
    w.begin_object().key("type").value("action").key("to").value(600).key("cards").begin_array().value("As").value("Kd").end_array()
        .key("ok").value(true).end_object();
    CHECK(w.str() == "{\"type\":\"action\",\"to\":600,\"cards\":[\"As\",\"Kd\"],\"ok\":true}");
    const std::string message = "{\"type\": \"action\", \"action\":\"raise\",\"to\": 600}";
    CHECK(json_field(message, "type") == "action" && json_field(message, "action") == "raise" && json_field(message, "to") == "600");
    CHECK(json_field(message, "missing").empty());
}
