#include "game/hand_state.h"

#include <algorithm>
#include <cassert>

#include "core/hand_eval.h"

namespace poker {

HandState::HandState(const GameConfig& config)
    : HandState(config, std::vector<int>(config.num_players, config.starting_stack)) {}

HandState::HandState(const GameConfig& config, std::vector<int> stacks)
    : config_(config), stacks_(std::move(stacks)) {
    const int n = num_players();
    assert(n >= 2);
    committed_.assign(n, 0);
    folded_.assign(n, 0);
    acted_.assign(n, 0);
    last_action_bet_.assign(n, -1);
    active_ = n;

    if (config_.bomb_ante > 0) {
        // Everyone antes and the flop is dealt. A stack shorter than the
        // ante is all-in for what it has.
        for (int i = 0; i < n; ++i) {
            committed_[i] = std::min(stacks_[i], config_.bomb_ante);
            bet_to_ = std::max(bet_to_, committed_[i]);
        }
        street_ = 1;
        street_base_ = bet_to_;
        last_raise_ = config_.big_blind;
        if (players_able_to_act() <= 1) {
            street_ = kNumStreets - 1;
            terminal_ = true;
            return;
        }
        to_act_ = next_to_act((n == 2 ? 1 : 0) - 1);
        return;
    }

    committed_[0] = std::min(stacks_[0], config_.small_blind);
    committed_[1] = std::min(stacks_[1], config_.big_blind);
    // Heads-up, an all-in short blind can only be called for the chips it
    // actually posted. Multiway players still owe the full nominal big blind.
    bet_to_ = n == 2 ? std::max(committed_[0], committed_[1]) : config_.big_blind;
    last_raise_ = config_.big_blind;

    const int first = n == 2 ? 0 : 2;
    to_act_ = next_to_act(first - 1);
    if (players_able_to_act() == 0 || round_complete()) start_street();
}

int HandState::pot() const {
    int total = 0;
    for (int c : committed_) total += c;
    return total;
}

int HandState::call_amount() const {
    return std::min(bet_to_ - committed_[to_act_], chips_behind(to_act_));
}

bool HandState::raise_can_be_called() const {
    for (int i = 0; i < num_players(); ++i) {
        if (i != to_act_ && !folded_[i] && chips_behind(i) > 0) return true;
    }
    return false;
}

bool HandState::raise_is_reopened() const {
    if (terminal_ || to_act_ < 0) return false;
    return last_action_bet_[to_act_] < 0 || bet_to_ - last_action_bet_[to_act_] >= last_raise_;
}

bool HandState::can_raise() const {
    return !terminal_ && to_act_ >= 0 && max_raise_to() > bet_to_ &&
           raise_can_be_called() && raise_is_reopened();
}

void HandState::append_key(std::vector<int>& key) const {
    key.insert(key.end(), {street_, to_act_, bet_to_, last_raise_, raises_, street_base_, terminal_});
    for (int i = 0; i < num_players(); ++i) {
        key.insert(key.end(), {stacks_[i], committed_[i], folded_[i] | acted_[i] << 1, last_action_bet_[i]});
    }
}

bool HandState::is_legal(Action action) const {
    if (terminal_) return false;
    switch (action.type) {
        case ActionType::Fold:
            // Folding with nothing to call is never needed; disallowing it
            // keeps the action space free of a dominated move.
            return committed_[to_act_] < bet_to_;
        case ActionType::Call:
            return true;
        case ActionType::Raise: {
            if (!can_raise()) return false;
            const int max_to = max_raise_to();
            if (action.raise_to <= bet_to_ || action.raise_to > max_to) return false;
            return action.raise_to >= min_raise_to() || action.raise_to == max_to;
        }
    }
    return false;
}

void HandState::apply(Action action) {
    assert(is_legal(action));
    const int seat = to_act_;
    switch (action.type) {
        case ActionType::Fold:
            folded_[seat] = 1;
            --active_;
            break;
        case ActionType::Call:
            committed_[seat] += call_amount();
            break;
        case ActionType::Raise:
            last_raise_ = std::max(last_raise_, action.raise_to - bet_to_);
            bet_to_ = action.raise_to;
            committed_[seat] = action.raise_to;
            std::fill(acted_.begin(), acted_.end(), 0);
            ++raises_;
            break;
    }
    acted_[seat] = 1;
    last_action_bet_[seat] = bet_to_;

    if (active_ == 1) {
        terminal_ = true;
        return;
    }
    if (round_complete()) {
        start_street();
    } else {
        to_act_ = next_to_act(seat);
    }
}

// A betting round is over when every player who can still act has acted since
// the last raise and has matched the bet.
bool HandState::round_complete() const {
    // With one HU player all-in, the other only acts while money is still
    // owed. A matched blind does not earn a check against an all-in opponent.
    if (num_players() == 2 && players_able_to_act() <= 1) {
        for (int i = 0; i < num_players(); ++i) {
            if (!folded_[i] && chips_behind(i) > 0 && committed_[i] < bet_to_) return false;
        }
        return true;
    }
    for (int i = 0; i < num_players(); ++i) {
        if (folded_[i] || chips_behind(i) == 0) continue;
        if (!acted_[i] || committed_[i] != bet_to_) return false;
    }
    return true;
}

int HandState::players_able_to_act() const {
    int count = 0;
    for (int i = 0; i < num_players(); ++i) count += !folded_[i] && chips_behind(i) > 0;
    return count;
}

// The next seat after `from` that has not folded and still has chips.
int HandState::next_to_act(int from) const {
    const int n = num_players();
    for (int step = 1; step <= n; ++step) {
        const int seat = ((from + step) % n + n) % n;
        if (!folded_[seat] && chips_behind(seat) > 0) return seat;
    }
    return -1;
}

// Moves to the next betting round, or ends the hand at a showdown. When at
// most one player still has chips there is no more betting, so the remaining
// rounds are skipped.
void HandState::start_street() {
    if (street_ == kNumStreets - 1 || players_able_to_act() <= 1) {
        street_ = kNumStreets - 1;
        terminal_ = true;
        return;
    }
    ++street_;
    std::fill(acted_.begin(), acted_.end(), 0);
    std::fill(last_action_bet_.begin(), last_action_bet_.end(), -1);
    last_raise_ = config_.big_blind;
    raises_ = 0;
    street_base_ = bet_to_;
    const int first = num_players() == 2 ? 1 : 0;
    to_act_ = next_to_act(first - 1);
}

uint32_t HandState::folded_mask() const {
    uint32_t mask = 0;
    for (int i = 0; i < num_players(); ++i) mask |= static_cast<uint32_t>(folded_[i]) << i;
    return mask;
}

// Side pots: slice the pot at each distinct amount committed. Each slice is
// split among the best hands of the players who paid into all of it.
double settle(const int* committed, uint32_t folded, const uint32_t* strength, int num_players, int seat) {
    int remaining = 0, pot = 0;
    for (int i = 0; i < num_players; ++i) {
        remaining += !(folded >> i & 1);
        pot += committed[i];
    }
    double result = -committed[seat];
    if (folded >> seat & 1) return result;
    if (remaining == 1) return result + pot;

    int levels[kMaxSeats];
    std::copy(committed, committed + num_players, levels);
    // Insertion sort: there are at most ten, and g++ 13 warns about std::sort here.
    for (int i = 1; i < num_players; ++i) {
        for (int j = i; j > 0 && levels[j] < levels[j - 1]; --j) std::swap(levels[j], levels[j - 1]);
    }
    const int count = static_cast<int>(std::unique(levels, levels + num_players) - levels);
    int previous = 0;
    for (int k = 0; k < count; ++k) {
        const int level = levels[k];
        if (level == 0) continue;
        int slice = 0, winners = 0;
        uint32_t best = 0;
        for (int i = 0; i < num_players; ++i) {
            slice += std::min(committed[i], level) - std::min(committed[i], previous);
            if ((folded >> i & 1) || committed[i] < level) continue;
            if (strength[i] > best) {
                best = strength[i];
                winners = 1;
            } else if (strength[i] == best) {
                ++winners;
            }
        }
        if (committed[seat] >= level && strength[seat] == best) result += static_cast<double>(slice) / winners;
        previous = level;
    }
    return result;
}

std::vector<double> HandState::payoffs(std::span<const std::array<Card, 2>> hole,
                                       std::span<const Card> board) const {
    assert(terminal_);
    const int n = num_players();
    uint32_t strength[kMaxSeats] = {};
    if (active_ > 1) {
        assert(static_cast<int>(hole.size()) == n && board.size() == 5);
        for (int i = 0; i < n; ++i) {
            if (folded_[i]) continue;
            const Card cards[7] = {hole[i][0], hole[i][1], board[0], board[1], board[2], board[3], board[4]};
            strength[i] = evaluate(cards, 7);
        }
    }
    std::vector<double> result(n);
    for (int i = 0; i < n; ++i) result[i] = settle(committed_.data(), folded_mask(), strength, n, i);
    return result;
}

}  // namespace poker
