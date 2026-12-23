// Runs a live table and speaks the table protocol: one JSON object per line,
// events on standard output and commands on standard input. The web server
// in web/server.py sits between this and the browser; any other client can
// use it the same way.
//
//   build/table_server --players human,six-small,rules [--stacks carry|reset] [--stack 10000] [--seed 1] [--auto yes]
//                      [--engines engines] [--player-files players]
//
// A seat named "human" is played by the client. Seats are numbered from 0.
// Amounts named "to" are a seat's total chips in on the current betting
// round ("raise to 600").
//
// Events (out):
//   table            the seats and the stakes, once at the start
//   waiting          ready to deal; send {"type":"next"} (not sent with --auto yes)
//   hand_start       button, blinds posted, stacks, and each human seat's hole cards
//   action_required  a human seat must act: what it costs to call and the legal raise range
//   action           what a seat did
//   street           new board cards
//   showdown         the hands shown
//   hand_end         net result and stacks for every seat, and all hole cards for the replay
//
// Commands (in):
//   {"type":"next"}
//   {"type":"action","action":"fold"}
//   {"type":"action","action":"call"}              check or call
//   {"type":"action","action":"raise","to":600}
//   {"type":"quit"}

#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <string>

#include "agents/players.h"
#include "core/hand_eval.h"
#include "table/json.h"
#include "table/table.h"

namespace {

using namespace poker;

void send(const JsonWriter& message) {
    std::printf("%s\n", message.str().c_str());
    std::fflush(stdout);
}

void write_cards(JsonWriter& w, const Card* cards, int count) {
    w.begin_array();
    for (int i = 0; i < count; ++i) w.value(card_to_string(cards[i]));
    w.end_array();
}

const char* kStreetNames[] = {"preflop", "flop", "turn", "river"};
const char* kCategoryNames[] = {"high card", "a pair", "two pair", "three of a kind", "a straight",
                                "a flush", "a full house", "four of a kind", "a straight flush"};

// A seat played by whoever is on the other end of the protocol.
class RemotePlayer : public SeatPlayer {
public:
    std::string name() const override { return "human"; }
    Action decide(const DecisionRequest& request) override {
        const HandState& state = *request.state;
        const int base = state.street_base();
        const bool can_raise = state.max_raise_to() > state.bet_to() && state.raise_can_be_called();
        JsonWriter w;
        w.begin_object().key("type").value("action_required").key("seat").value(request.table_seat)
            .key("to_call").value(state.call_amount()).key("can_check").value(state.call_amount() == 0)
            .key("can_raise").value(can_raise)
            .key("min_to").value(std::min(state.min_raise_to(), state.max_raise_to()) - base)
            .key("max_to").value(state.max_raise_to() - base)
            .key("street_bet").value(state.bet_to() - base)
            .key("committed").value(state.committed(request.position) - base)
            .key("pot").value(state.pot()).end_object();
        send(w);
        std::string line;
        while (std::getline(std::cin, line)) {
            const std::string type = json_field(line, "type");
            if (type == "quit") std::exit(0);
            if (type != "action") continue;
            const std::string action = json_field(line, "action");
            if (action == "fold") return Action::fold();
            if (action == "call" || action == "check") return Action::call();
            if (action == "raise") return Action::raise(base + std::atoi(json_field(line, "to").c_str()));
        }
        std::exit(0);
    }
};

class Broadcaster : public TableListener {
public:
    Broadcaster(const Table& table, std::vector<bool> human) : table_(table), human_(std::move(human)) {}

    void hand_started(const HandRecord& record, const HandState& hand) override {
        const int n = static_cast<int>(record.stacks.size());
        JsonWriter w;
        w.begin_object().key("type").value("hand_start").key("hand").value(static_cast<unsigned long long>(record.number))
            .key("button").value(record.button_seat)
            .key("sb").value(record.seat_of_position[0]).key("bb").value(record.seat_of_position[1]);
        std::vector<int> stacks(static_cast<size_t>(n)), posted(static_cast<size_t>(n));
        for (int p = 0; p < n; ++p) {
            stacks[static_cast<size_t>(record.seat_of_position[static_cast<size_t>(p)])] = record.stacks[static_cast<size_t>(p)];
            posted[static_cast<size_t>(record.seat_of_position[static_cast<size_t>(p)])] = hand.committed(p);
        }
        w.key("stacks").begin_array();
        for (const int s : stacks) w.value(s);
        w.end_array().key("posted").begin_array();
        for (const int s : posted) w.value(s);
        w.end_array().key("pot").value(hand.pot()).key("to_act").value(seat_to_act(record, hand));
        w.key("holes").begin_array();
        for (int p = 0; p < n; ++p) {
            const int seat = record.seat_of_position[static_cast<size_t>(p)];
            if (!human_[static_cast<size_t>(seat)]) continue;
            w.begin_object().key("seat").value(seat).key("cards");
            write_cards(w, record.hole[static_cast<size_t>(p)].data(), 2);
            w.end_object();
        }
        w.end_array().end_object();
        send(w);
    }

    void action_taken(const HandRecord& record, const RecordedAction& a, const HandState& hand) override {
        JsonWriter w;
        w.begin_object().key("type").value("action").key("seat").value(record.seat_of_position[static_cast<size_t>(a.position)])
            .key("kind").value(a.kind).key("all_in").value(a.all_in).key("added").value(a.added)
            .key("to").value(a.street_total).key("pot").value(a.pot)
            .key("stack").value(hand.chips_behind(a.position)).key("street").value(kStreetNames[a.street])
            .key("engine").value(a.engine).key("to_act").value(seat_to_act(record, hand)).end_object();
        send(w);
    }

    void street_dealt(const HandRecord& record, int street, const HandState& hand) override {
        static constexpr int kShown[] = {0, 3, 4, 5};
        JsonWriter w;
        w.begin_object().key("type").value("street").key("street").value(kStreetNames[street]).key("cards");
        write_cards(w, record.board.data(), kShown[street]);
        w.key("pot").value(hand.pot()).key("to_act").value(seat_to_act(record, hand)).end_object();
        send(w);
    }

    void hand_finished(const HandRecord& record, const std::vector<int>& stacks) override {
        const int n = static_cast<int>(record.stacks.size());
        if (record.showdown) {
            JsonWriter w;
            w.begin_object().key("type").value("showdown").key("hands").begin_array();
            for (int p = 0; p < n; ++p) {
                if (record.folded[static_cast<size_t>(p)]) continue;
                Card cards[7] = {record.hole[static_cast<size_t>(p)][0], record.hole[static_cast<size_t>(p)][1]};
                for (int i = 0; i < 5; ++i) cards[2 + i] = record.board[static_cast<size_t>(i)];
                w.begin_object().key("seat").value(record.seat_of_position[static_cast<size_t>(p)]).key("cards");
                write_cards(w, cards, 2);
                w.key("hand").value(kCategoryNames[category_of(evaluate(cards, 7))]).end_object();
            }
            w.end_array().end_object();
            send(w);
        }
        JsonWriter w;
        w.begin_object().key("type").value("hand_end").key("hand").value(static_cast<unsigned long long>(record.number))
            .key("showdown").value(record.showdown);
        std::vector<double> net(static_cast<size_t>(n));
        for (int p = 0; p < n; ++p) net[static_cast<size_t>(record.seat_of_position[static_cast<size_t>(p)])] = record.payoffs[static_cast<size_t>(p)];
        w.key("net").begin_array();
        for (const double v : net) w.value(v);
        w.end_array().key("stacks").begin_array();
        for (const int s : stacks) w.value(s);
        w.end_array().key("rebuys").begin_array();
        for (int s = 0; s < n; ++s) w.value(table_.rebuys(s));
        w.end_array().key("board");
        write_cards(w, record.board.data(), 5);
        w.key("board_shown").value(record.board_cards_shown).key("holes").begin_array();
        for (int p = 0; p < n; ++p) {
            w.begin_object().key("seat").value(record.seat_of_position[static_cast<size_t>(p)]).key("cards");
            write_cards(w, record.hole[static_cast<size_t>(p)].data(), 2);
            w.key("folded").value(record.folded[static_cast<size_t>(p)] != 0).end_object();
        }
        w.end_array().end_object();
        send(w);
    }

private:
    static int seat_to_act(const HandRecord& record, const HandState& hand) {
        return hand.is_terminal() ? -1 : record.seat_of_position[static_cast<size_t>(hand.player_to_act())];
    }
    const Table& table_;
    std::vector<bool> human_;
};

}  // namespace

int main(int argc, char** argv) {
    std::string names = "human,call", engines_directory = "engines", players_directory = "players";
    uint64_t seed = 1;
    bool automatic = false;
    TableConfig config;
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string flag = argv[i], value = argv[i + 1];
        if (flag == "--players") names = value;
        else if (flag == "--stacks") config.carry_stacks = value != "reset";
        else if (flag == "--stack") config.starting_stack = std::atoi(value.c_str());
        else if (flag == "--seed") seed = static_cast<uint64_t>(std::atoll(value.c_str()));
        else if (flag == "--auto") automatic = value == "yes";
        else if (flag == "--engines") engines_directory = value;
        else if (flag == "--player-files") players_directory = value;
        else return std::fprintf(stderr, "unknown flag %s\n", flag.c_str()), 2;
    }
    EngineStore engines(engines_directory);
    std::vector<std::unique_ptr<SeatPlayer>> owned;
    std::vector<SeatPlayer*> seats;
    std::vector<bool> human;
    std::istringstream list(names);
    std::string name, error;
    while (std::getline(list, name, ',')) {
        std::unique_ptr<SeatPlayer> player;
        if (name == "human") player = std::make_unique<RemotePlayer>();
        else player = make_player(name, engines, players_directory, seed + owned.size(), &error);
        if (!player) {
            JsonWriter w;
            w.begin_object().key("type").value("error").key("message").value(error).end_object();
            send(w);
            return 2;
        }
        human.push_back(name == "human");
        seats.push_back(player.get());
        owned.push_back(std::move(player));
    }
    if (seats.size() < 2 || seats.size() > 9) return std::fprintf(stderr, "a table has two to nine seats\n"), 2;

    Table table(config, seats, seed);
    Broadcaster broadcaster(table, human);
    {
        JsonWriter w;
        w.begin_object().key("type").value("table").key("small_blind").value(config.small_blind)
            .key("big_blind").value(config.big_blind).key("starting_stack").value(config.starting_stack)
            .key("carry_stacks").value(config.carry_stacks).key("seats").begin_array();
        for (size_t s = 0; s < seats.size(); ++s) {
            w.begin_object().key("seat").value(static_cast<int>(s)).key("name").value(human[s] ? "You" : seats[s]->name())
                .key("human").value(static_cast<bool>(human[s])).end_object();
        }
        w.end_array().end_object();
        send(w);
    }
    for (;;) {
        if (!automatic) {
            JsonWriter w;
            w.begin_object().key("type").value("waiting").end_object();
            send(w);
            std::string line;
            bool go = false;
            while (!go && std::getline(std::cin, line)) {
                const std::string type = json_field(line, "type");
                if (type == "quit") return 0;
                go = type == "next";
            }
            if (!go) return 0;
        }
        table.play_hand(&broadcaster);
    }
}
