// Remote players: the wire format and the far side, joined directly without
// a network in between.

#include "agents/remote.h"
#include "table/json.h"
#include "table/table.h"
#include "test.h"

using namespace poker;

namespace {

// A remote player whose "network" is a DecisionService in this process.
std::unique_ptr<RemotePlayer> through_service(DecisionService& service, const std::string& far_player, uint64_t seed, int* requests = nullptr) {
    const Transport transport = [&service, requests](const std::string& request, std::string& answer) {
        if (requests) ++*requests;
        answer = service.answer(request);
        return true;
    };
    return std::make_unique<RemotePlayer>("remote-" + far_player, far_player, transport, make_simple_player("fold", seed), seed);
}

}  // namespace

TEST(remote_action_text_round_trips) {
    for (const Action a : {Action::fold(), Action::call(), Action::raise(300), Action::raise(10000)}) {
        Action back;
        CHECK(action_from_text(action_to_text(a), back) && back.type == a.type && back.raise_to == a.raise_to);
    }
    Action out;
    CHECK(!action_from_text("", out) && !action_from_text("r", out) && !action_from_text("r-5", out) && !action_from_text("raise", out));
}

TEST(remote_player_plays_exactly_as_the_far_player_would_here) {
    // The same deals, once with the rule-following player at the table and
    // once with it behind the wire: the hole cards, board, stacks and history
    // must all arrive intact for every hand to end the same.
    EngineStore engines("engines");
    for (const int seats : {2, 6}) {
        std::vector<long> results[2];
        int requests = 0;
        for (int remote = 0; remote < 2; ++remote) {
            DecisionService service("engines", "players");
            std::vector<std::unique_ptr<SeatPlayer>> owned;
            std::vector<SeatPlayer*> players;
            for (int s = 0; s < seats; ++s) {
                if (s == 0 && remote) owned.push_back(through_service(service, "rules", 7, &requests));
                else owned.push_back(make_simple_player(s == 0 || s % 2 ? "rules" : "call", 7));
                players.push_back(owned.back().get());
            }
            TableConfig config;
            Table table(config, players, 42);
            for (int hand = 0; hand < 300; ++hand) {
                const HandRecord record = table.play_hand();
                CHECK(Table::verify(record, config));
                for (int s = 0; s < seats; ++s) results[remote].push_back(table.stack(s));
            }
            if (remote) CHECK(static_cast<RemotePlayer*>(owned[0].get())->failures() == 0);
        }
        // At least one decision a hand went over the wire.
        CHECK(requests >= 300 && results[0] == results[1]);
    }
}

TEST(remote_service_refuses_what_is_not_a_real_hand) {
    DecisionService service("engines", "players");
    const auto request = [](const std::string& hole, const std::string& board, const std::string& history, const std::string& player = "call") {
        return "{\"player\":\"" + player + "\",\"table\":\"t1\",\"hand\":3,\"seat\":0,\"position\":0,\"players\":2,\"small_blind\":50,\"big_blind\":100,"
               "\"stack\":10000,\"stacks\":\"10000 10000\",\"hole\":\"" + hole + "\",\"board\":\"" + board + "\",\"history\":\"" + history + "\"}";
    };
    CHECK(json_field(service.answer(request("As Kd", "", "")), "action") == "c");
    CHECK(json_field(service.answer(request("As Kd", "Qs 9d 4c", "r300 c c")), "action") == "c");
    // The same card twice, a board that does not match the betting round, an
    // illegal raise, not this seat's turn, an unknown player, a made-up path.
    CHECK(!json_field(service.answer(request("As As", "", "")), "error").empty());
    CHECK(!json_field(service.answer(request("As Kd", "Qs 9d 4c", "")), "error").empty());
    CHECK(!json_field(service.answer(request("As Kd", "", "r120")), "error").empty());
    CHECK(!json_field(service.answer(request("As Kd", "", "r300")), "error").empty());
    CHECK(!json_field(service.answer(request("As Kd", "", "", "nobody-by-this-name")), "error").empty());
    CHECK(!json_field(service.answer(request("As Kd", "", "", "../engines/x")), "error").empty());
    CHECK(!json_field(service.answer("not json at all"), "error").empty());
    // A player that is itself remote is not served: it would ask this machine again.
    CHECK(!json_field(service.answer(request("As Kd", "", "", "far-away")), "error").empty());
}

TEST(remote_service_needs_no_table_or_hand_number) {
    // A caller of its own sends only the hand as it stands.
    DecisionService service("engines", "players");
    const auto request = [](const std::string& hole, const std::string& board, const std::string& history, int position) {
        return "{\"player\":\"rules\",\"position\":" + std::to_string(position) + ",\"players\":2,\"small_blind\":50,\"big_blind\":100,"
               "\"stack\":10000,\"stacks\":\"10000 10000\",\"hole\":\"" + hole + "\",\"board\":\"" + board + "\",\"history\":\"" + history + "\"}";
    };
    CHECK(json_field(service.answer(request("As Ad", "", "", 0)), "action") == "r300");
    CHECK(!json_field(service.answer(request("As Ad", "Qs 9d 4c", "r300 c c", 0)), "action").empty());
    // A different hand with the same cards and stacks, straight after: answered as its own hand.
    CHECK(json_field(service.answer(request("As Ad", "", "", 0)), "action") == "r300");
    CHECK(json_field(service.answer(request("7c 2d", "", "", 0)), "action") == "f");
}

TEST(remote_player_falls_back_when_the_far_machine_fails) {
    const Transport dead = [](const std::string&, std::string&) { return false; };
    RemotePlayer player("r", "rules", dead, make_simple_player("call", 1), 1);
    GameConfig game;
    game.num_players = 2;
    HandState state(game);
    DecisionRequest request;
    request.game = game;
    request.stacks = {10000, 10000};
    request.hole = {*parse_card("As"), *parse_card("Kd")};
    request.state = &state;
    CHECK(player.decide(request).type == ActionType::Call && player.failures() == 1 && player.last_engine() == "fallback:call");
    // An answer that is not legal here is not played either.
    const Transport lying = [](const std::string&, std::string& answer) { return answer = "{\"action\":\"r99999\",\"engine\":\"x\"}", true; };
    RemotePlayer other("r", "rules", lying, make_simple_player("call", 1), 1);
    CHECK(other.decide(request).type == ActionType::Call && other.failures() == 1);
}
