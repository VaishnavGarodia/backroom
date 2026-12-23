#include "agents/players.h"

#include <algorithm>
#include <fstream>
#include <sstream>

#include "agents/remote.h"
#include "core/hand_eval.h"

namespace poker {

namespace {

class TracedSimplePlayer : public SeatPlayer {
public:
    const PolicyTrace& last_policy() const override { return policy_; }
protected:
    Action record(Action selected) {
        policy_ = PolicyTrace::point_mass(name(), selected);
        return selected;
    }
private:
    PolicyTrace policy_;
};

class CallPlayer : public TracedSimplePlayer {
public:
    std::string name() const override { return "call"; }
    Action decide(const DecisionRequest&) override { return record(Action::call()); }
};

class FoldPlayer : public TracedSimplePlayer {
public:
    std::string name() const override { return "fold"; }
    Action decide(const DecisionRequest& request) override {
        return record(request.state->call_amount() == 0 ? Action::call() : Action::fold());
    }
};

class RandomPlayer : public SeatPlayer {
public:
    explicit RandomPlayer(uint64_t seed) : rng_(seed, 11) {}
    std::string name() const override { return "random"; }
    Action decide(const DecisionRequest& request) override {
        const HandState& state = *request.state;
        const uint32_t pick = rng_.below(3);
        const int low = std::min(state.min_raise_to(), state.max_raise_to()), high = state.max_raise_to();
        if (pick == 0 && state.is_legal(Action::fold())) return Action::fold();
        if (pick == 2 && state.can_raise()) {
            return Action::raise(low + static_cast<int>(rng_.below(static_cast<uint32_t>(high - low + 1))));
        }
        return Action::call();
    }

private:
    Rng rng_;
};

// A simple, readable opponent: plays good starting hands, bets when it has a
// pair or better, calls small bets with less, and never bluffs.
// What the board alone makes. The evaluator takes five to seven cards, so a
// flop or a turn is counted by hand: with fewer than five cards the board can
// only pair up. (Asked for a three-card board the evaluator answered
// nonsense, and the rule-based player then took every flop and turn hand for
// one its hole cards added nothing to: it folded two pair to any bet.)
HandCategory board_category(const std::vector<Card>& board) {
    if (board.size() >= 5) return category_of(evaluate(board.data(), static_cast<int>(board.size())));
    int count[kNumRanks] = {};
    for (const Card card : board) ++count[rank_of(card)];
    int pairs = 0, most = 0;
    for (const int n : count) pairs += n == 2, most = std::max(most, n);
    return most == 4 ? kQuads : most == 3 ? kTrips : pairs == 2 ? kTwoPair : pairs == 1 ? kPair : kHighCard;
}

class RulesPlayer : public TracedSimplePlayer {
public:
    std::string name() const override { return "rules"; }
    Action decide(const DecisionRequest& request) override { return record(choose(request)); }
private:
    Action choose(const DecisionRequest& request) {
        const HandState& state = *request.state;
        const int pot = state.pot(), to_call = state.call_amount();
        const auto raise_by_pot = [&](double fraction) {
            const int to = state.bet_to() + static_cast<int>(fraction * (pot + to_call));
            return Action::raise(std::clamp(to, std::min(state.min_raise_to(), state.max_raise_to()), state.max_raise_to()));
        };
        const bool can_raise = state.can_raise();
        const int high = std::max(rank_of(request.hole[0]), rank_of(request.hole[1]));
        const int low = std::min(rank_of(request.hole[0]), rank_of(request.hole[1]));
        const bool pair = high == low, suited = suit_of(request.hole[0]) == suit_of(request.hole[1]);

        if (request.board.empty()) {
            // Ranks: 0 is a deuce, 12 an ace.
            const bool premium = (pair && high >= 8) || (high == 12 && low >= 10);
            const bool playable = pair || (high >= 9 && low >= 8) || (high == 12 && suited) || (suited && high - low == 1 && low >= 4);
            if (premium) return can_raise ? raise_by_pot(1.0) : Action::call();
            if (playable) return to_call <= 4 * request.game.big_blind ? Action::call() : Action::fold();
            return to_call == 0 ? Action::call() : Action::fold();
        }
        Card cards[7] = {request.hole[0], request.hole[1]};
        for (size_t i = 0; i < request.board.size(); ++i) cards[2 + i] = request.board[i];
        const HandCategory mine = category_of(evaluate(cards, static_cast<int>(2 + request.board.size())));
        const HandCategory shared = board_category(request.board);
        const bool improved = mine > shared;  // the hole cards add something to the board
        if (improved && mine >= kTwoPair) return can_raise ? raise_by_pot(0.75) : Action::call();
        if (improved && mine == kPair) {
            if (to_call == 0) return can_raise ? raise_by_pot(0.5) : Action::call();
            return to_call <= pot / 2 ? Action::call() : Action::fold();
        }
        return to_call == 0 ? Action::call() : Action::fold();
    }
};

}  // namespace

std::unique_ptr<SeatPlayer> make_simple_player(const std::string& kind, uint64_t seed) {
    if (kind == "call") return std::make_unique<CallPlayer>();
    if (kind == "fold") return std::make_unique<FoldPlayer>();
    if (kind == "random") return std::make_unique<RandomPlayer>(seed);
    if (kind == "rules") return std::make_unique<RulesPlayer>();
    return nullptr;
}

double RoutingPlayer::stack_depth(const DecisionRequest& request) {
    const size_t seat = static_cast<size_t>(request.position);
    if (seat >= request.stacks.size() || request.game.big_blind <= 0) return 0;
    int largest_other = 0;
    for (size_t i = 0; i < request.stacks.size(); ++i) {
        if (i != seat) largest_other = std::max(largest_other, request.stacks[i]);
    }
    // In a bomb pot there are no blinds to measure against: the depth is in antes.
    const int unit = request.game.bomb_ante > 0 ? request.game.bomb_ante : request.game.big_blind;
    return static_cast<double>(std::min(request.stacks[seat], largest_other)) / unit;
}

bool RoutingPlayer::eligible(const Route& route, int trained_players, int actual_players, double depth, bool folded_fallback) {
    if (!route.fits_depth(depth)) return false;
    if (trained_players == actual_players) return route.fits(actual_players, depth);
    // The configured range identifies the trained engine's intended table.
    // A larger model is never used for more actual players than it knows.
    return folded_fallback && actual_players >= 2 && trained_players > actual_players &&
           route.fits(trained_players, depth);
}

int RoutingPlayer::preferred_route(const std::vector<int>& eligible_counts, bool folded_fallback) {
    int selected = -1;
    for (size_t i = 0; i < eligible_counts.size(); ++i) {
        if (eligible_counts[i] <= 0) continue;
        if (selected < 0 || eligible_counts[i] < eligible_counts[static_cast<size_t>(selected)]) selected = static_cast<int>(i);
        if (!folded_fallback) break;
    }
    return selected;
}

bool RoutingPlayer::without_folded_seat(const DecisionRequest& request, DecisionRequest& reduced) {
    const int players = request.game.num_players;
    if (players < 4 || static_cast<int>(request.stacks.size()) != players) return false;
    HandState state(request.game, request.stacks);
    std::vector<char> acted(static_cast<size_t>(players), 0);
    for (size_t i = 0; i < request.history.size() && !state.is_terminal(); ++i) {
        const int seat = state.player_to_act();
        const Action action = request.history[i];
        if (action.type == ActionType::Fold && state.street() == 0 && seat >= 2 && !acted[static_cast<size_t>(seat)] &&
            state.committed(seat) == 0 && seat != request.position) {
            reduced = request;
            reduced.game.num_players = players - 1;
            reduced.stacks.erase(reduced.stacks.begin() + seat);
            reduced.history.erase(reduced.history.begin() + static_cast<std::ptrdiff_t>(i));
            if (request.position > seat) --reduced.position;
            reduced.state = nullptr;  // the real hand's; the engines read the fields above
            return true;
        }
        acted[static_cast<size_t>(seat)] = 1;
        if (!state.is_legal(action)) return false;
        state.apply(action);
    }
    return false;
}

Action RoutingPlayer::decide(const DecisionRequest& real) {
    last_actual_players_ = real.game.num_players;
    last_trained_players_ = 0;
    last_on_tree_ = false;
    last_think_ = ThinkReport();
    last_policy_ = {};
    // The hand the routes are asked about: the real one, or the one with a folded seat left out.
    DecisionRequest smaller;
    const DecisionRequest* asked = &real;
    for (const Reduction& rule : reductions_) {
        const double depth = stack_depth(real);
        if (rule.players == real.game.num_players && depth >= rule.min_stack && depth < rule.max_stack && without_folded_seat(real, smaller)) {
            asked = &smaller;
            break;
        }
    }
    const DecisionRequest& request = *asked;
    const double depth = stack_depth(request);
    std::vector<int> eligible_counts(routes_.size());
    for (size_t i = 0; i < routes_.size(); ++i) {
        const Route& route = routes_[i];
        // A bomb pot goes only to an engine trained on bomb pots, and an
        // ordinary hand never does. Nobody has folded when a bomb pot
        // begins, so an engine for more players cannot stand in.
        const bool bomb = request.game.bomb_ante > 0;
        if (bomb != (route.engine->game().bomb_ante > 0)) continue;
        if (eligible(route, route.engine->num_players(), request.game.num_players, depth, folded_fallback_ && !bomb) &&
            route.engine->can_play(request, folded_fallback_)) eligible_counts[i] = route.engine->num_players();
    }
    const int selected = preferred_route(eligible_counts, folded_fallback_);
    if (selected >= 0) {
        Engine* engine = routes_[static_cast<size_t>(selected)].engine;
        last_engine_ = engine->name();
        last_trained_players_ = engine->num_players();
        const Action action = engine->decide(request);
        last_on_tree_ = engine->last_on_tree();
        last_think_ = engine->last_think();
        last_policy_ = engine->last_policy();
        return action;
    }
    last_engine_ = "fallback:" + fallback_->name();
    ++fallback_decisions_;
    const Action selected_action = fallback_->decide(real);
    last_policy_ = fallback_->last_policy();
    return selected_action;
}

std::unique_ptr<SeatPlayer> make_player(const std::string& name, EngineStore& engines, const std::string& players_directory,
                                        uint64_t seed, std::string* error) {
    if (auto simple = make_simple_player(name, seed)) return simple;
    const std::string path = players_directory + "/" + name + ".txt";
    std::ifstream in(path);
    if (!in) {
        if (error) *error = "no player named '" + name + "' (looked for " + path + ")";
        return nullptr;
    }
    std::vector<RoutingPlayer::Route> routes;
    std::unique_ptr<SeatPlayer> fallback = make_simple_player("fold", seed);
    std::string remote_url, remote_player;
    double remote_timeout = 30;
    bool folded_fallback = false;
    std::vector<RoutingPlayer::Reduction> reductions;
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream words(line.substr(0, line.find('#')));
        std::string key, first, second, third, fourth;
        if (!(words >> key)) continue;
        words >> first >> second >> third >> fourth;
        if (key == "engine" || key == "route") {
            RoutingPlayer::Route route;
            const std::string engine_name = key == "engine" ? first : second;
            if (key == "engine") {
                route.min_players = 2, route.max_players = kMaxSeats;
            } else {
                const auto dash = first.find('-');
                route.min_players = std::stoi(first.substr(0, dash));
                route.max_players = dash == std::string::npos ? route.min_players : std::stoi(first.substr(dash + 1));
            }
            // An optional stack range in big blinds after the engine: stack LOW-HIGH, stack LOW-, stack -HIGH.
            const std::string& word = key == "engine" ? second : third;
            const std::string& range = key == "engine" ? third : fourth;
            if (!word.empty()) {
                const auto dash = range.find('-');
                if (word != "stack" || dash == std::string::npos) {
                    if (error) *error = path + ": after the engine name expected 'stack LOW-HIGH' in big blinds";
                    return nullptr;
                }
                try {
                    if (dash > 0) route.min_stack = std::stod(range.substr(0, dash));
                    if (dash + 1 < range.size()) route.max_stack = std::stod(range.substr(dash + 1));
                } catch (const std::exception&) {
                    if (error) *error = path + ": unreadable stack range '" + range + "'";
                    return nullptr;
                }
                if (route.min_stack >= route.max_stack) {
                    if (error) *error = path + ": empty stack range '" + range + "'";
                    return nullptr;
                }
            }
            route.engine = engines.get(engine_name, error);
            if (!route.engine) return nullptr;
            routes.push_back(route);
        } else if (key == "without_folded") {
            // without_folded PLAYERS [stack LOW-HIGH]
            RoutingPlayer::Reduction rule;
            const auto dash = third.find('-');
            try {
                rule.players = std::stoi(first);
                if (!second.empty()) {
                    if (second != "stack" || dash == std::string::npos) throw std::invalid_argument("stack");
                    if (dash > 0) rule.min_stack = std::stod(third.substr(0, dash));
                    if (dash + 1 < third.size()) rule.max_stack = std::stod(third.substr(dash + 1));
                }
            } catch (const std::exception&) {
                if (error) *error = path + ": without_folded needs a number of players and may have 'stack LOW-HIGH' in big blinds";
                return nullptr;
            }
            if (rule.players < 4 || rule.min_stack >= rule.max_stack) {
                if (error) *error = path + ": without_folded is for four players or more and a stack range that is not empty";
                return nullptr;
            }
            reductions.push_back(rule);
        } else if (key == "folded_fallback") {
            if ((first != "yes" && first != "no") || !second.empty()) {
                if (error) *error = path + ": folded_fallback must be yes or no";
                return nullptr;
            }
            folded_fallback = first == "yes";
        } else if (key == "remote") {
            // A player on another machine (agents/remote.h): its address and its name there.
            remote_url = first, remote_player = second;
            if (remote_url.rfind("http", 0) != 0 || remote_player.empty()) {
                if (error) *error = path + ": remote needs an address and a player name";
                return nullptr;
            }
        } else if (key == "remote_timeout") {
            remote_timeout = std::stod(first);
        } else if (key == "fallback") {
            // A built-in player, or another player file: a remote player can
            // fall back to an engine on this machine.
            fallback = first == name ? nullptr : make_player(first, engines, players_directory, seed, nullptr);
            if (!fallback) {
                if (error) *error = path + ": unknown fallback '" + first + "'";
                return nullptr;
            }
        } else {
            if (error) *error = path + ": unknown setting '" + key + "'";
            return nullptr;
        }
    }
    if (!remote_url.empty()) {
        if (!routes.empty() || folded_fallback || !reductions.empty()) {
            if (error) *error = path + ": a player is either remote or routed to engines here, not both";
            return nullptr;
        }
        return std::make_unique<RemotePlayer>(name, remote_player, curl_transport(remote_url, remote_timeout), std::move(fallback), seed);
    }
    return std::make_unique<RoutingPlayer>(name, std::move(routes), std::move(fallback), folded_fallback, std::move(reductions));
}

}  // namespace poker
