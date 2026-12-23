#include "reference_subgame.h"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>

#include "abstraction/parallel.h"
#include "core/hand_eval.h"

namespace poker {

namespace {

constexpr int kH = kNumHoleCardPairs;
// With both players' cards and four board cards known, 44 cards can come on the river.
constexpr float kRiverChance = 1.0f / 44.0f;

}  // namespace

ReferenceSubgame::ReferenceSubgame(const HandState& root, const Card* board, int board_cards, const BetMenu& menu, const Range reach[2], int threads,
                 const std::vector<Action>& path)
    : path_(path), root_street_(board_cards == 5 ? 3 : 2), threads_(std::max(1, threads)), root_pot_(static_cast<float>(root.pot())) {
    assert(root.num_players() == 2 && (board_cards == 4 || board_cards == 5) && !root.is_terminal());
    for (int i = 0; i < board_cards; ++i) {
        board_[static_cast<size_t>(i)] = board[i];
        board_mask_ |= 1ull << board[i];
    }
    const auto& pairs = hole_pairs();
    for (int p = 0; p < 2; ++p) {
        for (int h = 0; h < kH; ++h) {
            const bool blocked = (board_mask_ >> pairs[static_cast<size_t>(h)][0] & 1) || (board_mask_ >> pairs[static_cast<size_t>(h)][1] & 1);
            reach_[p][static_cast<size_t>(h)] = blocked ? 0.0f : reach[p][static_cast<size_t>(h)];
        }
    }

    // Hand strengths for the real river, or for each river card that can come.
    const int worlds = root_street_ == 3 ? 1 : kNumCards;
    strength_.assign(static_cast<size_t>(worlds) * kH, 0.0f);
    order_.resize(static_cast<size_t>(worlds));
    for (int w = 0; w < worlds; ++w) {
        Card cards[7];
        for (int i = 0; i < 4; ++i) cards[2 + i] = board_[static_cast<size_t>(i)];
        uint64_t used = board_mask_;
        if (root_street_ == 3) {
            cards[6] = board_[4];
        } else {
            if (board_mask_ >> w & 1) continue;
            cards[6] = static_cast<Card>(w);
            used |= 1ull << w;
        }
        float* strength = &strength_[static_cast<size_t>(w) * kH];
        for (int h = 0; h < kH; ++h) {
            const auto& pair = pairs[static_cast<size_t>(h)];
            if ((used >> pair[0] & 1) || (used >> pair[1] & 1)) continue;
            cards[0] = pair[0], cards[1] = pair[1];
            strength[h] = static_cast<float>(evaluate(cards, 7));
            order_[static_cast<size_t>(w)].push_back(static_cast<uint16_t>(h));
        }
        std::sort(order_[static_cast<size_t>(w)].begin(), order_[static_cast<size_t>(w)].end(),
                  [&](uint16_t a, uint16_t b) { return strength[a] < strength[b]; });
    }

    menu_ = &menu;
    path_node_ = -1;
    build(root, root_street_ == 3, 0);
    size_t total = 0;
    for (Node& node : nodes_) {
        if (node.kind != Kind::Decision) continue;
        node.offset = total;
        total += static_cast<size_t>(node.river && root_street_ == 2 ? kNumCards : 1) * kH * node.actions.size();
    }
    regret_.assign(total, 0.0f);
    average_.assign(total, 0.0f);
}

int ReferenceSubgame::build(const HandState& state, bool river_known, size_t depth) {
    const int id = static_cast<int>(nodes_.size());
    nodes_.emplace_back();
    constexpr size_t kOffPath = ~size_t{0};
    if (state.is_terminal()) {
        Node& node = nodes_[static_cast<size_t>(id)];
        node.river = river_known;
        if (state.is_showdown()) {
            node.kind = Kind::Showdown;
            node.amount = static_cast<float>(std::min(state.committed(0), state.committed(1)));
        } else {
            node.kind = Kind::Fold;
            node.player = state.has_folded(0) ? 0 : 1;
            node.amount = static_cast<float>(state.committed(node.player));
        }
        return id;
    }
    if (!river_known && state.street() == 3) {
        nodes_[static_cast<size_t>(id)].kind = Kind::Chance;
        const int child = build(state, true, kOffPath);
        nodes_[static_cast<size_t>(id)].children = {child};
        return id;
    }
    std::vector<Action> actions;
    menu_->actions(state, actions);
    int forced = -1;
    if (depth != kOffPath && depth == path_.size()) path_node_ = id;
    if (depth != kOffPath && depth < path_.size()) {
        // The action really taken here: make sure the tree has it.
        const Action taken = path_[depth];
        const auto same = [&](const Action& a) { return a.type == taken.type && (taken.type != ActionType::Raise || a.raise_to == taken.raise_to); };
        auto found = std::find_if(actions.begin(), actions.end(), same);
        if (found == actions.end()) {
            found = actions.insert(std::find_if(actions.begin(), actions.end(), [&](const Action& a) {
                return a.type == ActionType::Raise && a.raise_to > taken.raise_to; }), taken);
        }
        forced = static_cast<int>(found - actions.begin());
    }
    {
        Node& node = nodes_[static_cast<size_t>(id)];
        node.forced = forced;
        node.kind = Kind::Decision;
        node.player = static_cast<uint8_t>(state.player_to_act());
        node.river = river_known;
        node.actions = actions;
    }
    ++decisions_;
    std::vector<int> children;
    for (size_t a = 0; a < actions.size(); ++a) {
        HandState next = state;
        next.apply(actions[a]);
        children.push_back(build(next, river_known, static_cast<int>(a) == forced ? depth + 1 : kOffPath));
    }
    nodes_[static_cast<size_t>(id)].children = std::move(children);
    return id;
}

size_t ReferenceSubgame::slot(const Node& node, int world) const {
    const size_t w = node.river && root_street_ == 2 ? static_cast<size_t>(world) : 0;
    return node.offset + w * kH * node.actions.size();
}

int ReferenceSubgame::action_index(int node, Action action) const {
    const std::vector<Action>& actions = nodes_[static_cast<size_t>(node)].actions;
    for (size_t a = 0; a < actions.size(); ++a) {
        if (actions[a].type == action.type && (action.type != ActionType::Raise || actions[a].raise_to == action.raise_to)) return static_cast<int>(a);
    }
    return -1;
}

int ReferenceSubgame::child_decision(int node, int action) const {
    const Node& parent = nodes_[static_cast<size_t>(node)];
    const int child = parent.children[static_cast<size_t>(action)];
    const Node& next = nodes_[static_cast<size_t>(child)];
    return next.kind == Kind::Decision && next.river == parent.river ? child : -1;
}

// Regret matching, or the average strategy, for every hand at a node.
void ReferenceSubgame::current_strategy(const Node& node, int world, std::vector<float>& sigma, bool average) const {
    const size_t n = node.actions.size();
    const float* source = (average ? average_.data() : regret_.data()) + slot(node, world);
    sigma.resize(kH * n);
    for (int h = 0; h < kH; ++h) {
        const float* row = source + static_cast<size_t>(h) * n;
        float sum = 0;
        for (size_t a = 0; a < n; ++a) sum += std::max(row[a], 0.0f);
        float* out = &sigma[static_cast<size_t>(h) * n];
        for (size_t a = 0; a < n; ++a) out[a] = sum > 0 ? std::max(row[a], 0.0f) / sum : 1.0f / static_cast<float>(n);
    }
}

// The strategy as the other player should see it: at a node on the real
// path, every hand takes the real action at least a little.
void ReferenceSubgame::tremble(const Node& node, std::vector<float>& sigma) const {
    if (node.forced < 0) return;
    const size_t n = node.actions.size();
    for (int h = 0; h < kH; ++h) {
        float* row = &sigma[static_cast<size_t>(h) * n];
        for (size_t a = 0; a < n; ++a) row[a] = (1 - kTremble) * row[a] + (static_cast<int>(a) == node.forced ? kTremble : 0.0f);
    }
}

// The value to each of the traverser's hands of a showdown, against the
// opponent's weighted hands: one sweep up the hands in order of strength
// for the hands beaten, one sweep down for the hands lost to. Opponent hands
// that share a card with the traverser's are taken back out per card.
void ReferenceSubgame::showdown(int world, float amount, const float* q, float* values) const {
    const auto& pairs = hole_pairs();
    const auto& order = order_[static_cast<size_t>(world)];
    const float* strength = strength_of(world);
    std::fill(values, values + kH, 0.0f);
    const size_t n = order.size();
    float sum = 0;
    float by_card[kNumCards] = {};
    for (size_t i = 0; i < n;) {
        size_t j = i;
        while (j < n && strength[order[j]] == strength[order[i]]) ++j;
        for (size_t k = i; k < j; ++k) {
            const auto& pair = pairs[order[k]];
            values[order[k]] = amount * (sum - by_card[pair[0]] - by_card[pair[1]]);
        }
        for (size_t k = i; k < j; ++k) {
            const auto& pair = pairs[order[k]];
            const float w = q[order[k]];
            sum += w, by_card[pair[0]] += w, by_card[pair[1]] += w;
        }
        i = j;
    }
    sum = 0;
    std::fill(by_card, by_card + kNumCards, 0.0f);
    for (size_t i = n; i > 0;) {
        size_t j = i;
        while (j > 0 && strength[order[j - 1]] == strength[order[i - 1]]) --j;
        for (size_t k = j; k < i; ++k) {
            const auto& pair = pairs[order[k]];
            values[order[k]] -= amount * (sum - by_card[pair[0]] - by_card[pair[1]]);
        }
        for (size_t k = j; k < i; ++k) {
            const auto& pair = pairs[order[k]];
            const float w = q[order[k]];
            sum += w, by_card[pair[0]] += w, by_card[pair[1]] += w;
        }
        i = j;
    }
}

void ReferenceSubgame::fold(const Node& node, int traverser, const float* q, float* values) const {
    const auto& pairs = hole_pairs();
    float sum = 0;
    float by_card[kNumCards] = {};
    for (int h = 0; h < kH; ++h) {
        const float w = q[h];
        if (w == 0) continue;
        sum += w, by_card[pairs[static_cast<size_t>(h)][0]] += w, by_card[pairs[static_cast<size_t>(h)][1]] += w;
    }
    const float amount = node.player == traverser ? -node.amount : node.amount;
    for (int h = 0; h < kH; ++h) {
        const auto& pair = pairs[static_cast<size_t>(h)];
        values[h] = amount * (sum - by_card[pair[0]] - by_card[pair[1]] + q[h]);
    }
}

// One pass of CFR for `traverser` below `node`. `values[h]` comes back as the
// traverser's expected winnings with hand h, summed over the opponent's
// weighted hands. With `best_response` the traverser takes the best action
// for each hand and the opponent plays its average strategy.
void ReferenceSubgame::traverse(int id, int world, int traverser, const float* opponent_reach, const float* own_reach, float* values,
                       bool best_response, bool update) {
    const Node& node = nodes_[static_cast<size_t>(id)];
    if (node.kind == Kind::Fold) return fold(node, traverser, opponent_reach, values);
    if (node.kind == Kind::Showdown && node.river) return showdown(world, node.amount, opponent_reach, values);

    if (node.kind == Kind::Chance || node.kind == Kind::Showdown) {
        // Every river card that can come. Each card is a separate world with
        // its own numbers, so the cards can be worked on at the same time.
        const auto& pairs = hole_pairs();
        std::vector<int> cards;
        for (int c = 0; c < kNumCards; ++c) {
            if (!(board_mask_ >> c & 1)) cards.push_back(c);
        }
        std::vector<std::vector<float>> results(cards.size());
        const auto work = [&](size_t begin, size_t end, int) {
            std::vector<float> q(kH), mine(kH);
            for (size_t i = begin; i < end; ++i) {
                const int c = cards[i];
                for (int h = 0; h < kH; ++h) {
                    const bool has = pairs[static_cast<size_t>(h)][0] == c || pairs[static_cast<size_t>(h)][1] == c;
                    q[static_cast<size_t>(h)] = has ? 0.0f : opponent_reach[h];
                    mine[static_cast<size_t>(h)] = has ? 0.0f : own_reach[h];
                }
                results[i].assign(kH, 0.0f);
                if (node.kind == Kind::Showdown) showdown(c, node.amount, q.data(), results[i].data());
                else traverse(node.children[0], c, traverser, q.data(), mine.data(), results[i].data(), best_response, update);
            }
        };
        if (threads_ > 1) parallel_for(cards.size(), threads_, 1, work);
        else work(0, cards.size(), 0);
        std::fill(values, values + kH, 0.0f);
        for (size_t i = 0; i < cards.size(); ++i) {
            const int c = cards[i];
            for (int h = 0; h < kH; ++h) {
                if (pairs[static_cast<size_t>(h)][0] != c && pairs[static_cast<size_t>(h)][1] != c) values[h] += kRiverChance * results[i][static_cast<size_t>(h)];
            }
        }
        return;
    }

    const size_t n = node.actions.size();
    std::vector<float> sigma, child_values(kH), reach(kH);
    if (node.player != traverser) {
        current_strategy(node, world, sigma, best_response || !update);
        tremble(node, sigma);
        std::fill(values, values + kH, 0.0f);
        for (size_t a = 0; a < n; ++a) {
            for (int h = 0; h < kH; ++h) reach[static_cast<size_t>(h)] = opponent_reach[h] * sigma[static_cast<size_t>(h) * n + a];
            traverse(node.children[a], world, traverser, reach.data(), own_reach, child_values.data(), best_response, update);
            for (int h = 0; h < kH; ++h) values[h] += child_values[static_cast<size_t>(h)];
        }
        return;
    }

    current_strategy(node, world, sigma, !update);
    std::vector<float> action_values(kH * n);
    for (size_t a = 0; a < n; ++a) {
        for (int h = 0; h < kH; ++h) reach[static_cast<size_t>(h)] = own_reach[h] * sigma[static_cast<size_t>(h) * n + a];
        traverse(node.children[a], world, traverser, opponent_reach, best_response ? own_reach : reach.data(), child_values.data(),
                 best_response, update);
        for (int h = 0; h < kH; ++h) action_values[static_cast<size_t>(h) * n + a] = child_values[static_cast<size_t>(h)];
    }
    float* regret = regret_.data() + slot(node, world);
    float* average = average_.data() + slot(node, world);
    const float weight = static_cast<float>(iterations_ + 1);  // later iterations count for more
    for (int h = 0; h < kH; ++h) {
        const float* row = &action_values[static_cast<size_t>(h) * n];
        const float* s = &sigma[static_cast<size_t>(h) * n];
        if (best_response) {
            values[h] = *std::max_element(row, row + n);
            continue;
        }
        float value = 0;
        for (size_t a = 0; a < n; ++a) value += s[a] * row[a];
        values[h] = value;
        if (!update) continue;
        for (size_t a = 0; a < n; ++a) {
            // CFR+: regrets never go below zero.
            regret[static_cast<size_t>(h) * n + a] = std::max(0.0f, regret[static_cast<size_t>(h) * n + a] + row[a] - value);
            average[static_cast<size_t>(h) * n + a] += weight * own_reach[h] * s[a];
        }
    }
}

void ReferenceSubgame::solve(int iterations) {
    std::vector<float> values(kH);
    for (int i = 0; i < iterations; ++i) {
        for (int p = 0; p < 2; ++p) {
            traverse(0, 0, p, reach_[1 - p].data(), reach_[p].data(), values.data(), false, true);
        }
        ++iterations_;
    }
}

void ReferenceSubgame::solve_for(double seconds, int min_iterations) {
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    while (iterations_ < min_iterations || std::chrono::duration<double>(Clock::now() - start).count() < seconds) solve(1);
}

void ReferenceSubgame::strategy(int id, std::vector<float>& probability) const {
    const Node& node = nodes_[static_cast<size_t>(id)];
    assert(node.kind == Kind::Decision && !(node.river && root_street_ == 2));
    current_strategy(node, 0, probability, true);
    tremble(node, probability);
}

double ReferenceSubgame::root_value(int player, bool best_response) {
    std::vector<float> values(kH);
    traverse(0, 0, player, reach_[1 - player].data(), reach_[player].data(), values.data(), best_response, false);
    // Average over the deals that can happen: the player's hand, and an
    // opponent hand that shares no card with it.
    const auto& pairs = hole_pairs();
    const float* q = reach_[1 - player].data();
    double sum = 0, by_card[kNumCards] = {};
    for (int h = 0; h < kH; ++h) {
        sum += q[h], by_card[pairs[static_cast<size_t>(h)][0]] += q[h], by_card[pairs[static_cast<size_t>(h)][1]] += q[h];
    }
    double total = 0, weight = 0;
    for (int h = 0; h < kH; ++h) {
        const double mine = reach_[player][static_cast<size_t>(h)];
        if (mine == 0) continue;
        total += mine * values[static_cast<size_t>(h)];
        weight += mine * (sum - by_card[pairs[static_cast<size_t>(h)][0]] - by_card[pairs[static_cast<size_t>(h)][1]] + q[h]);
    }
    return weight > 0 ? total / weight : 0;
}

double ReferenceSubgame::exploitability() const {
    auto* self = const_cast<ReferenceSubgame*>(this);  // these passes read but do not change the solution
    // Each player's gain from a best response over its own average strategy,
    // against the other with its trembles in (see Subgame::exploitability).
    double gain = 0;
    for (int p = 0; p < 2; ++p) gain += self->root_value(p, true) - self->root_value(p, false);
    return gain / 2 / root_pot_;
}

}  // namespace poker
