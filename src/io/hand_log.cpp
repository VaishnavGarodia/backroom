#include "io/hand_log.h"

#include <charconv>
#include <cstdlib>

namespace poker {

namespace {

std::vector<std::string_view> split(std::string_view text, char separator) {
    std::vector<std::string_view> parts;
    size_t start = 0;
    while (true) {
        const size_t end = text.find(separator, start);
        if (end == std::string_view::npos) {
            parts.push_back(text.substr(start));
            return parts;
        }
        parts.push_back(text.substr(start, end - start));
        start = end + 1;
    }
}

bool fail(std::string* error, std::string message) {
    if (error) *error = std::move(message);
    return false;
}

bool parse_cards(std::string_view text, std::vector<Card>* out, std::string* error) {
    if (text.size() % 2 != 0) return fail(error, "odd-length card string: " + std::string(text));
    for (size_t i = 0; i < text.size(); i += 2) {
        const auto card = parse_card(text.substr(i, 2));
        if (!card) return fail(error, "bad card: " + std::string(text.substr(i, 2)));
        out->push_back(*card);
    }
    return true;
}

}  // namespace

std::optional<LoggedHand> parse_logged_hand(std::string_view line, std::string* error) {
    while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.remove_suffix(1);
    const auto fields = split(line, ':');
    if (fields.size() != 6 || fields[0] != "STATE") {
        fail(error, "expected 6 colon-separated fields starting with STATE");
        return std::nullopt;
    }

    LoggedHand hand;
    if (std::from_chars(fields[1].data(), fields[1].data() + fields[1].size(), hand.index).ec != std::errc{}) {
        fail(error, "bad hand index");
        return std::nullopt;
    }
    hand.actions = std::string(fields[2]);

    // Hole cards for every seat, then one "/"-separated group per board round.
    const auto card_groups = split(fields[3], '/');
    for (const auto seat_cards : split(card_groups[0], '|')) {
        std::vector<Card> pair;
        if (!parse_cards(seat_cards, &pair, error)) return std::nullopt;
        if (pair.size() != 2) {
            fail(error, "expected two hole cards per seat");
            return std::nullopt;
        }
        hand.hole.push_back({pair[0], pair[1]});
    }
    for (size_t i = 1; i < card_groups.size(); ++i) {
        if (!parse_cards(card_groups[i], &hand.board, error)) return std::nullopt;
    }

    for (const auto payoff : split(fields[4], '|')) {
        hand.payoffs.push_back(std::strtod(std::string(payoff).c_str(), nullptr));
    }
    for (const auto name : split(fields[5], '|')) hand.names.emplace_back(name);

    if (hand.payoffs.size() != hand.hole.size() || hand.names.size() != hand.hole.size()) {
        fail(error, "cards, payoffs and names disagree on the number of seats");
        return std::nullopt;
    }
    return hand;
}

std::optional<std::vector<double>> replay_logged_hand(const LoggedHand& hand, const GameConfig& config,
                                                      std::string* error) {
    GameConfig table = config;
    table.num_players = static_cast<int>(hand.hole.size());
    HandState state(table);

    int rounds_seen = 0;
    const std::string& actions = hand.actions;
    for (size_t i = 0; i < actions.size();) {
        const char symbol = actions[i];
        if (symbol == '/') {
            ++rounds_seen;
            ++i;
            continue;
        }

        Action action;
        if (symbol == 'f') {
            action = Action::fold();
            ++i;
        } else if (symbol == 'c') {
            action = Action::call();
            ++i;
        } else if (symbol == 'r') {
            int amount = 0;
            const auto parsed = std::from_chars(actions.data() + i + 1, actions.data() + actions.size(), amount);
            if (parsed.ec != std::errc{}) {
                fail(error, "raise without an amount at position " + std::to_string(i));
                return std::nullopt;
            }
            action = Action::raise(amount);
            i = static_cast<size_t>(parsed.ptr - actions.data());
        } else {
            fail(error, std::string("unknown action symbol '") + symbol + "'");
            return std::nullopt;
        }

        if (state.is_terminal()) {
            fail(error, "log has an action after the engine ended the hand");
            return std::nullopt;
        }
        if (state.street() != rounds_seen) {
            fail(error, "log is on betting round " + std::to_string(rounds_seen) + " but the engine is on " +
                            std::to_string(state.street()));
            return std::nullopt;
        }
        if (!state.is_legal(action)) {
            fail(error, "illegal action '" + std::string(1, symbol) + "' at position " + std::to_string(i));
            return std::nullopt;
        }
        state.apply(action);
    }

    if (!state.is_terminal()) {
        fail(error, "log ended but the engine expects more actions");
        return std::nullopt;
    }
    if (state.is_showdown() && hand.board.size() != 5) {
        fail(error, "showdown without a full board");
        return std::nullopt;
    }
    return state.payoffs(hand.hole, hand.board);
}

}  // namespace poker
