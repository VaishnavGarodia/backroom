#include "agents/remote.h"

#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <sstream>

#include "core/rng.h"
#include "table/json.h"

extern char** environ;

namespace poker {

std::string action_to_text(Action action) {
    if (action.type == ActionType::Fold) return "f";
    if (action.type == ActionType::Call) return "c";
    return "r" + std::to_string(action.raise_to);
}

bool action_from_text(const std::string& text, Action& action) {
    if (text == "f") return action = Action::fold(), true;
    if (text == "c") return action = Action::call(), true;
    if (text.size() < 2 || text[0] != 'r' || text.find_first_not_of("0123456789", 1) != std::string::npos || text.size() > 10) return false;
    return action = Action::raise(std::stoi(text.substr(1))), true;
}

std::string encode_request(const DecisionRequest& request, const std::string& player, const std::string& table) {
    std::string stacks, board, history;
    for (const int s : request.stacks) stacks += (stacks.empty() ? "" : " ") + std::to_string(s);
    for (const Card c : request.board) board += (board.empty() ? "" : " ") + card_to_string(c);
    for (const Action a : request.history) history += (history.empty() ? "" : " ") + action_to_text(a);
    JsonWriter out;
    out.begin_object();
    out.key("player").value(player).key("table").value(table);
    out.key("hand").value(static_cast<unsigned long long>(request.hand_number));
    out.key("seat").value(request.table_seat).key("position").value(request.position);
    out.key("players").value(request.game.num_players);
    out.key("small_blind").value(request.game.small_blind).key("big_blind").value(request.game.big_blind);
    out.key("stack").value(request.game.starting_stack);
    if (request.game.bomb_ante > 0) out.key("bomb_ante").value(request.game.bomb_ante);
    out.key("stacks").value(stacks);
    out.key("hole").value(card_to_string(request.hole[0]) + " " + card_to_string(request.hole[1]));
    out.key("board").value(board).key("history").value(history);
    out.end_object();
    return out.str();
}

namespace {

std::string error_line(const std::string& message) {
    JsonWriter out;
    out.begin_object().key("error").value(message).end_object();
    return out.str();
}

// A whole number from a request, within [low, high]; false otherwise.
bool number(const std::string& line, const char* key, long low, long high, long& out) {
    const std::string text = json_field(line, key);
    if (text.empty() || text.size() > 12 || text.find_first_not_of("0123456789") != std::string::npos) return false;
    out = std::stol(text);
    return out >= low && out <= high;
}

std::vector<std::string> words(const std::string& text) {
    std::istringstream in(text);
    std::vector<std::string> out;
    for (std::string w; in >> w;) out.push_back(w);
    return out;
}

// Runs curl with its whole configuration on standard input, so that neither
// the key nor the hand shows in the machine's list of running programs.
bool run_curl(const std::string& config, std::string& output) {
    int to_child[2], from_child[2];
    if (pipe(to_child) != 0) return false;
    if (pipe(from_child) != 0) return close(to_child[0]), close(to_child[1]), false;
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, to_child[0], 0);
    posix_spawn_file_actions_adddup2(&actions, from_child[1], 1);
    for (const int fd : {to_child[0], to_child[1], from_child[0], from_child[1]}) posix_spawn_file_actions_addclose(&actions, fd);
    char program[] = "curl", flag[] = "-K", dash[] = "-";
    char* const arguments[] = {program, flag, dash, nullptr};
    pid_t child = 0;
    const int failed = posix_spawnp(&child, "curl", &actions, nullptr, arguments, environ);
    posix_spawn_file_actions_destroy(&actions);
    close(to_child[0]);
    close(from_child[1]);
    if (failed != 0) return close(to_child[1]), close(from_child[0]), false;
    size_t sent = 0;
    while (sent < config.size()) {
        const ssize_t n = write(to_child[1], config.data() + sent, config.size() - sent);
        if (n <= 0) break;
        sent += static_cast<size_t>(n);
    }
    close(to_child[1]);
    output.clear();
    char buffer[4096];
    for (ssize_t n; (n = read(from_child[0], buffer, sizeof buffer)) > 0;) output.append(buffer, static_cast<size_t>(n));
    close(from_child[0]);
    int status = 0;
    waitpid(child, &status, 0);
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

// Text inside a double-quoted value of a curl configuration.
std::string quoted(const std::string& text) {
    std::string out;
    for (const char c : text) {
        if (c == '"' || c == '\\') out += '\\';
        if (c != '\n' && c != '\r') out += c;
    }
    return out;
}

}  // namespace

Transport curl_transport(const std::string& url, double timeout_seconds) {
    return [url, timeout_seconds](const std::string& request, std::string& answer) {
        const char* key = std::getenv("POKER_ENGINE_KEY");
        std::string config = "silent\nfail\n";
        config += "url = \"" + quoted(url) + "\"\n";
        config += "max-time = " + std::to_string(static_cast<int>(timeout_seconds)) + "\n";
        config += "header = \"Content-Type: application/json\"\n";
        if (key) config += "header = \"Authorization: Bearer " + quoted(key) + "\"\n";
        config += "data = \"" + quoted(request) + "\"\n";
        return run_curl(config, answer);
    };
}

RemotePlayer::RemotePlayer(std::string name, std::string remote_player, Transport transport, std::unique_ptr<SeatPlayer> fallback, uint64_t seed)
    : name_(std::move(name)), remote_player_(std::move(remote_player)), transport_(std::move(transport)), fallback_(std::move(fallback)) {
    // A name for this table that no other table asking the same machine will have.
    const auto now = static_cast<uint64_t>(std::chrono::system_clock::now().time_since_epoch().count());
    Rng rng(seed ^ now, static_cast<uint64_t>(getpid()));
    char text[20];
    std::snprintf(text, sizeof text, "%016llx", static_cast<unsigned long long>(rng.next()));
    table_ = text;
}

Action RemotePlayer::decide(const DecisionRequest& request) {
    std::string answer;
    Action action;
    if (!transport_(encode_request(request, remote_player_, table_), answer)) {
        last_error_ = "could not reach the other machine";
    } else if (const std::string error = json_field(answer, "error"); !error.empty()) {
        last_error_ = error;
    } else if (!action_from_text(json_field(answer, "action"), action) || (request.state && !request.state->is_legal(action))) {
        last_error_ = "the other machine's answer was not a legal action";
    } else {
        last_engine_ = "remote:" + json_field(answer, "engine");
        return action;
    }
    ++failures_;
    last_engine_ = "fallback:" + fallback_->name();
    return fallback_->decide(request);
}

std::string DecisionService::answer(const std::string& line) {
    const auto start = std::chrono::steady_clock::now();
    const std::string player_name = json_field(line, "player");
    std::string table_name = json_field(line, "table");
    const auto plain = [](const std::string& s) {
        return !s.empty() && s.size() <= 64 && s.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_") == std::string::npos;
    };
    if (!plain(player_name) || (!table_name.empty() && !plain(table_name))) return error_line("a request needs the name of a player");

    DecisionRequest request;
    long hand = 0, seat = 0, position = 0, players = 0, small_blind = 0, big_blind = 0, stack = 0;
    // The hand number and the seat are optional (see the table name below).
    const bool has_hand = !json_field(line, "hand").empty(), has_seat = !json_field(line, "seat").empty();
    if ((has_hand && !number(line, "hand", 0, 1L << 40, hand)) || (has_seat && !number(line, "seat", 0, poker::kMaxSeats, seat)) ||
        !number(line, "players", 2, 9, players) ||
        !number(line, "position", 0, players - 1, position) || !number(line, "small_blind", 1, 1 << 24, small_blind) ||
        !number(line, "big_blind", small_blind, 1 << 24, big_blind) || !number(line, "stack", 1, 1 << 30, stack)) {
        return error_line("a number in the request is missing or out of range");
    }
    request.hand_number = static_cast<uint64_t>(hand);
    request.numbered = has_hand;
    request.table_seat = static_cast<int>(has_seat ? seat : position);
    seat = request.table_seat;
    request.position = static_cast<int>(position);
    request.game.num_players = static_cast<int>(players);
    request.game.small_blind = static_cast<int>(small_blind);
    request.game.big_blind = static_cast<int>(big_blind);
    request.game.starting_stack = static_cast<int>(stack);
    // A bomb pot: every player has put this in and the history begins on the flop.
    long bomb_ante = 0;
    if (!json_field(line, "bomb_ante").empty() && !number(line, "bomb_ante", 0, 1 << 30, bomb_ante)) return error_line("bad bomb_ante");
    request.game.bomb_ante = static_cast<int>(bomb_ante);
    for (const std::string& w : words(json_field(line, "stacks"))) {
        if (w.size() > 10 || w.find_first_not_of("0123456789") != std::string::npos) return error_line("bad stacks");
        request.stacks.push_back(std::stoi(w));
    }
    if (static_cast<long>(request.stacks.size()) != players) return error_line("there must be one stack for each player");
    for (const int s : request.stacks) {
        if (s <= 0) return error_line("every player dealt in needs chips");
    }

    // Cards: two hole cards, a board of 0, 3, 4 or 5, and none twice.
    uint64_t used = 0;
    std::vector<Card> cards;
    for (const std::string& w : words(json_field(line, "hole") + " " + json_field(line, "board"))) {
        const auto card = parse_card(w);
        if (!card || (used >> *card & 1)) return error_line("bad cards");
        used |= 1ull << *card;
        cards.push_back(*card);
    }
    if (cards.size() != 2 && cards.size() != 5 && cards.size() != 6 && cards.size() != 7) return error_line("bad cards");
    request.hole = {cards[0], cards[1]};
    request.board.assign(cards.begin() + 2, cards.end());

    // Play the history through: it must be a legal hand that has reached
    // this seat's turn, on the betting round the board says.
    HandState state(request.game, request.stacks);
    for (const std::string& w : words(json_field(line, "history"))) {
        Action action;
        if (state.is_terminal() || !action_from_text(w, action) || !state.is_legal(action)) return error_line("the history is not a legal hand");
        state.apply(action);
        request.history.push_back(action);
    }
    constexpr size_t kBoard[kNumStreets] = {0, 3, 4, 5};
    if (state.is_terminal() || state.player_to_act() != request.position || request.board.size() != kBoard[state.street()]) {
        return error_line("the hand is not at this seat's turn");
    }
    request.state = &state;
    // The caller's limits for this decision, all optional.
    long think_min = 0, think = 0, think_bank = 0;
    const bool limits_ok = (json_field(line, "think_min_ms").empty() || number(line, "think_min_ms", 0, 600000, think_min)) &&
                           (json_field(line, "think_ms").empty() || number(line, "think_ms", 0, 600000, think)) &&
                           (json_field(line, "think_bank_ms").empty() || number(line, "think_bank_ms", 0, 600000, think_bank));
    if (!limits_ok) return error_line("a thinking time in the request is not a number of milliseconds");
    request.think_min_ms = static_cast<int>(think_min);
    request.think_ms = static_cast<int>(think);
    request.think_bank_ms = static_cast<int>(think_bank);

    // The player for this seat of this table: made on first use and kept, so
    // an engine can carry its work from one decision of a hand to the next.
    // Which hand this is. A caller with its own tables can say (a table name,
    // a hand number, a seat). One that only has the hand in front of it need
    // not: the hand is then known by its own contents, the seat's cards and
    // the stacks. Either way this only finds work already done for the hand;
    // the engine checks that it really is the same hand before using it.
    bool named = !table_name.empty();
    uint64_t content = 1469598103934665603ull;
    if (!named) {
        const std::string identity = json_field(line, "hole") + "|" + json_field(line, "stacks") + "|" + std::to_string(position) + "|" + std::to_string(hand);
        for (const char c : identity) content = (content ^ static_cast<unsigned char>(c)) * 1099511628211ull;
        table_name = "hand-" + std::to_string(content);
    }
    const std::string seat_key = player_name + "/" + table_name + "/" + std::to_string(seat);
    auto found = seats_.find(seat_key);
    if (found == seats_.end()) {
        std::string error;
        auto player = make_player(player_name, engines_, players_directory_, next_table_, &error);
        if (!player) return error_line(error);
        // A player that itself asks another machine would wait on this one for ever.
        if (dynamic_cast<RemotePlayer*>(player.get())) return error_line("that player is not on this machine");
        if (seats_.size() >= kMaxRemembered) {
            auto oldest = seats_.begin();
            for (auto it = seats_.begin(); it != seats_.end(); ++it) {
                if (it->second.last_used < oldest->second.last_used) oldest = it;
            }
            seats_.erase(oldest);
        }
        auto numbered = table_numbers_.find(table_name);
        if (numbered == table_numbers_.end()) {
            if (table_numbers_.size() >= 4 * kMaxRemembered) table_numbers_.clear();
            numbered = table_numbers_.emplace(table_name, named ? next_table_++ : content).first;
        }
        found = seats_.emplace(seat_key, Seat{std::move(player), numbered->second, 0}).first;
    }
    Seat& at = found->second;
    at.last_used = ++clock_;
    request.table = at.table;

    Action action = at.player->decide(request);
    const bool corrected = !state.is_legal(action);
    if (corrected) action = state.is_legal(Action::call()) ? Action::call() : Action::fold();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    JsonWriter out;
    out.begin_object().key("action").value(action_to_text(action)).key("engine").value(at.player->last_engine());
    out.key("ms").value(static_cast<long long>(ms));
    // Keep the real hand's size distinct from the strategy's training tree.
    // These fields also make the final legality guard visible to callers.
    const auto* routed = dynamic_cast<const RoutingPlayer*>(at.player.get());
    const int trained = routed ? routed->last_trained_players() : 0;
    out.key("actual_players").value(request.game.num_players);
    out.key("engine_players").value(trained);
    out.key("folded_seats").value(trained > request.game.num_players ? trained - request.game.num_players : 0);
    out.key("blueprint_on_tree").value(routed ? routed->last_on_tree() : false);
    out.key("action_corrected").value(corrected);
    // How the decision was reached: from the blueprint at once, or by a
    // search, and whether that search settled or went into the time bank.
    const ThinkReport think_report = routed ? routed->last_think() : ThinkReport();
    out.key("searched").value(think_report.searched);
    out.key("settled").value(think_report.settled);
    out.key("used_time_bank").value(think_report.used_bank);
    const PolicyTrace& policy = at.player->last_policy();
    // A corrected answer is not the sampled action; do not mislabel its
    // probability as the engine's policy. Existing correction metadata stays.
    if (!corrected && !policy.actions.empty() && same_policy_action(policy.selected, action)) {
        out.key("policy").begin_object().key("source").value(policy.source);
        out.key("selected").value(action_to_text(policy.selected));
        out.key("actions").begin_array();
        for (const PolicyAction& option : policy.actions) {
            out.begin_object().key("action").value(action_to_text(option.action));
            out.key("probability").value_precise(option.probability).end_object();
        }
        out.end_array().end_object();
    }
    out.end_object();
    return out.str();
}

}  // namespace poker
