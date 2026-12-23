#include "search/subgame.h"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>

#include "abstraction/parallel.h"
#include "core/hand_eval.h"

namespace poker {

namespace {

struct PairTable {
    std::array<std::array<Card, 2>, kNumHoleCardPairs> pairs;
    std::array<std::array<int16_t, kNumCards>, kNumCards> index;
    PairTable() {
        int n = 0;
        for (int a = 0; a < kNumCards; ++a) {
            for (int b = a + 1; b < kNumCards; ++b) {
                pairs[static_cast<size_t>(n)] = {static_cast<Card>(a), static_cast<Card>(b)};
                index[static_cast<size_t>(a)][static_cast<size_t>(b)] = index[static_cast<size_t>(b)][static_cast<size_t>(a)] = static_cast<int16_t>(n++);
            }
        }
    }
};
const PairTable& table() {
    static const PairTable t;
    return t;
}

constexpr int kH = kNumHoleCardPairs;
// With both players' cards and four board cards known, 44 cards can come on the river.
constexpr float kRiverChance = 1.0f / 44.0f;

}  // namespace

int hole_pair_index(Card a, Card b) { return table().index[a][b]; }
const std::array<std::array<Card, 2>, kNumHoleCardPairs>& hole_pairs() { return table().pairs; }

Subgame::Subgame(const HandState& root, const Card* board, int board_cards, const BetMenu& menu, const Range reach[2], int threads,
                 const std::vector<Action>& path, bool later_average)
    : path_(path), later_average_(later_average), root_street_(board_cards == 5 ? 3 : 2), root_pot_(static_cast<float>(root.pot())) {
    assert(root.players_in_hand() == 2 && (board_cards == 4 || board_cards == 5) && !root.is_terminal());
    // The two players still in, in seat order, and what the players who
    // folded left behind. That money goes to whoever wins; counting half of
    // it as won and half as lost by each keeps the game between the two
    // zero-sum without changing what either should do.
    int found = 0, live = 0;
    for (int seat = 0; seat < root.num_players(); ++seat) {
        if (root.has_folded(seat)) continue;
        seat_[found++] = seat;
        live += root.committed(seat);
    }
    dead_half_ = static_cast<float>(root.pot() - live) / 2;
    for (int i = 0; i < board_cards; ++i) {
        board_[static_cast<size_t>(i)] = board[i];
        board_mask_ |= 1ull << board[i];
    }
    const auto& pairs = hole_pairs();

    // Fills in a level's hands from a list of pairs; with a complete board,
    // works out their strengths and puts them in order.
    const auto fill = [&](Level& level, const std::vector<uint16_t>& hands, const Card* full_board) {
        std::vector<std::pair<float, uint16_t>> ranked;
        Card cards[7];
        if (full_board) std::copy(full_board, full_board + 5, cards + 2);
        for (const uint16_t h : hands) {
            float strength = 0;
            if (full_board) {
                cards[0] = pairs[h][0], cards[1] = pairs[h][1];
                strength = static_cast<float>(evaluate(cards, 7));
            }
            ranked.emplace_back(strength, h);
        }
        if (full_board) std::stable_sort(ranked.begin(), ranked.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
        level.size = static_cast<int>(ranked.size());
        for (const auto& [strength, h] : ranked) {
            level.pair.push_back(h);
            level.card0.push_back(pairs[h][0]);
            level.card1.push_back(pairs[h][1]);
            level.strength.push_back(strength);
        }
    };

    std::vector<uint16_t> possible;
    for (int h = 0; h < kH; ++h) {
        if (!(board_mask_ >> pairs[static_cast<size_t>(h)][0] & 1) && !(board_mask_ >> pairs[static_cast<size_t>(h)][1] & 1)) possible.push_back(static_cast<uint16_t>(h));
    }
    levels_.resize(root_street_ == 3 ? 1 : 1 + kNumCards);
    fill(levels_[0], possible, root_street_ == 3 ? board_.data() : nullptr);
    const Level& first = levels_[0];
    world_stride_ = static_cast<size_t>(first.size);
    if (root_street_ == 2) {
        // One level for each river card: the hands of level 0 that do not hold it.
        world_stride_ = 0;
        for (int c = 0; c < kNumCards; ++c) {
            if (board_mask_ >> c & 1) continue;
            river_cards_.push_back(c);
            Card full[5] = {board_[0], board_[1], board_[2], board_[3], static_cast<Card>(c)};
            std::vector<uint16_t> hands;
            std::vector<uint16_t> where(kH, 0);
            for (int i = 0; i < first.size; ++i) {
                where[first.pair[static_cast<size_t>(i)]] = static_cast<uint16_t>(i);
                if (first.card0[static_cast<size_t>(i)] != c && first.card1[static_cast<size_t>(i)] != c) hands.push_back(first.pair[static_cast<size_t>(i)]);
            }
            Level& level = levels_[static_cast<size_t>(c) + 1];
            fill(level, hands, full);
            for (const uint16_t h : level.pair) level.parent.push_back(where[h]);
            world_stride_ = std::max(world_stride_, static_cast<size_t>(level.size));
        }
    }
    for (int p = 0; p < 2; ++p) {
        for (int i = 0; i < first.size; ++i) reach_[p].push_back(reach[p][first.pair[static_cast<size_t>(i)]]);
    }

    menu_ = &menu;
    path_node_ = -1;
    build(root, root_street_ == 3, 0);
    // The first betting round's numbers come first, then one copy of the
    // river's for each river card.
    size_t total = 0, first_round = 0;
    for (const bool per_card : {false, true}) {
        for (Node& node : nodes_) {
            if (node.kind != Kind::Decision || (node.river && root_street_ == 2) != per_card) continue;
            node.offset = total;
            total += (per_card ? kNumCards * world_stride_ : static_cast<size_t>(first.size)) * node.actions.size();
        }
        if (!per_card) first_round = total;
    }
    regret_.assign(total, 0.0f);
    average_.assign(later_average_ ? total : first_round, 0.0f);

    pool_ = std::make_unique<ThreadPool>(std::max(1, threads));
    scratch_.resize(static_cast<size_t>(pool_->size()));
    for (Scratch& s : scratch_) s.memory.resize(size_t{1} << 21);
}

int Subgame::build(const HandState& state, bool river_known, size_t depth) {
    const int id = static_cast<int>(nodes_.size());
    nodes_.emplace_back();
    constexpr size_t kOffPath = ~size_t{0};
    if (state.is_terminal()) {
        Node& node = nodes_[static_cast<size_t>(id)];
        node.river = river_known;
        if (state.is_showdown()) {
            node.kind = Kind::Showdown;
            node.amount = static_cast<float>(std::min(state.committed(seat_[0]), state.committed(seat_[1]))) + dead_half_;
        } else {
            node.kind = Kind::Fold;
            node.player = state.has_folded(seat_[0]) ? 0 : 1;
            node.amount = static_cast<float>(state.committed(seat_[node.player])) + dead_half_;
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
        node.player = static_cast<uint8_t>(state.player_to_act() == seat_[0] ? 0 : 1);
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

size_t Subgame::slot(const Node& node, int world) const {
    const bool per_card = node.river && root_street_ == 2;
    return node.offset + (per_card ? static_cast<size_t>(world) * world_stride_ * node.actions.size() : 0);
}

int Subgame::action_index(int node, Action action) const {
    const std::vector<Action>& actions = nodes_[static_cast<size_t>(node)].actions;
    for (size_t a = 0; a < actions.size(); ++a) {
        if (actions[a].type == action.type && (action.type != ActionType::Raise || actions[a].raise_to == action.raise_to)) return static_cast<int>(a);
    }
    return -1;
}

int Subgame::child_decision(int node, int action) const {
    const Node& parent = nodes_[static_cast<size_t>(node)];
    const int child = parent.children[static_cast<size_t>(action)];
    const Node& next = nodes_[static_cast<size_t>(child)];
    return next.kind == Kind::Decision && next.river == parent.river ? child : -1;
}

// Regret matching, or the average strategy, for every hand at a node:
// sigma[action * hands + hand]. With `trembling`, at a node on the real path
// every hand also takes the real action a small share of the time, which is
// how the other player should see it.
void Subgame::node_strategy(const Node& node, int world, float* sigma, bool average, bool trembling) const {
    const size_t n = node.actions.size();
    const size_t hands = static_cast<size_t>(level_of(node, world).size);
    // A subgame from the turn that keeps no average for its rivers answers with the last iteration's strategy there.
    const bool have_average = later_average_ || !(node.river && root_street_ == 2);
    const float* source = (average && have_average ? average_.data() : regret_.data()) + slot(node, world);
    // The first row doubles as the running total until the end.
    std::vector<float>& total = totals();
    total.assign(hands, 0.0f);
    for (size_t a = 0; a < n; ++a) {
        const float* row = source + a * hands;
        float* out = sigma + a * hands;
        for (size_t h = 0; h < hands; ++h) {
            out[h] = row[h] > 0 ? row[h] : 0.0f;
            total[h] += out[h];
        }
    }
    const float uniform = 1.0f / static_cast<float>(n);
    for (size_t a = 0; a < n; ++a) {
        float* out = sigma + a * hands;
        for (size_t h = 0; h < hands; ++h) out[h] = total[h] > 0 ? out[h] / total[h] : uniform;
    }
    if (trembling && node.forced >= 0) {
        for (size_t a = 0; a < n; ++a) {
            float* out = sigma + a * hands;
            const float add = static_cast<int>(a) == node.forced ? tremble_ : 0.0f;
            for (size_t h = 0; h < hands; ++h) out[h] = (1 - tremble_) * out[h] + add;
        }
    }
}

// The value to each of the traverser's hands of a showdown, against the
// opponent's weighted hands. The hands are in order of strength: one sweep
// up for the hands beaten, one sweep down for the hands lost to. Opponent
// hands that share a card with the traverser's are taken back out per card.
void Subgame::showdown(const Level& level, float amount, const float* q, float* values) const {
    const size_t n = static_cast<size_t>(level.size);
    const float* strength = level.strength.data();
    const uint8_t *c0 = level.card0.data(), *c1 = level.card1.data();
    float sum = 0;
    float by_card[kNumCards] = {};
    for (size_t i = 0; i < n;) {
        size_t j = i;
        while (j < n && strength[j] == strength[i]) ++j;
        for (size_t k = i; k < j; ++k) values[k] = amount * (sum - by_card[c0[k]] - by_card[c1[k]]);
        for (size_t k = i; k < j; ++k) sum += q[k], by_card[c0[k]] += q[k], by_card[c1[k]] += q[k];
        i = j;
    }
    sum = 0;
    std::fill(by_card, by_card + kNumCards, 0.0f);
    for (size_t i = n; i > 0;) {
        size_t j = i;
        while (j > 0 && strength[j - 1] == strength[i - 1]) --j;
        for (size_t k = j; k < i; ++k) values[k] -= amount * (sum - by_card[c0[k]] - by_card[c1[k]]);
        for (size_t k = j; k < i; ++k) sum += q[k], by_card[c0[k]] += q[k], by_card[c1[k]] += q[k];
        i = j;
    }
}

// A fold: the traverser wins or loses `amount` against every opponent hand
// that shares no card with its own.
void Subgame::fold(const Level& level, float amount, const float* q, float* values) const {
    const size_t n = static_cast<size_t>(level.size);
    const uint8_t *c0 = level.card0.data(), *c1 = level.card1.data();
    float sum = 0;
    float by_card[kNumCards] = {};
    for (size_t h = 0; h < n; ++h) sum += q[h], by_card[c0[h]] += q[h], by_card[c1[h]] += q[h];
    for (size_t h = 0; h < n; ++h) values[h] = amount * (sum - by_card[c0[h]] - by_card[c1[h]] + q[h]);
}

// One pass of CFR for `traverser` below `node`. `values[h]` comes back as the
// traverser's expected winnings with hand h, summed over the opponent's
// weighted hands. With `best_response` the traverser takes the best action
// for each hand and the opponent plays its average strategy.
void Subgame::traverse(Scratch& scratch, int id, int world, int traverser, const float* opponent_reach, const float* own_reach,
                       float* values, bool best_response, bool update) {
    const Node& node = nodes_[static_cast<size_t>(id)];
    const Level& level = level_of(node, world);
    const size_t hands = static_cast<size_t>(level.size);
    if (node.kind == Kind::Fold) return fold(level, node.player == traverser ? -node.amount : node.amount, opponent_reach, values);
    if (node.kind == Kind::Showdown && node.river) return showdown(level, node.amount, opponent_reach, values);
    const size_t mark = scratch.top;

    if (node.kind == Kind::Chance || node.kind == Kind::Showdown) {
        // The river card is still to come. See pass() for the three stages.
        if (stage_ == Stage::Collect) {
            pending_.push_back(id);
            pending_reach_.insert(pending_reach_.end(), opponent_reach, opponent_reach + hands);
            pending_reach_.insert(pending_reach_.end(), own_reach, own_reach + hands);
        } else {
            const float* done = pending_values_.data() + cursor_++ * hands;
            std::copy(done, done + hands, values);
        }
        return;
    }

    const size_t n = node.actions.size();
    float* sigma = scratch.take(n * hands);
    float* reach = scratch.take(hands);
    if (node.player != traverser) {
        node_strategy(node, world, sigma, best_response || !update, true);
        float* child_values = scratch.take(hands);
        std::fill(values, values + hands, 0.0f);
        for (size_t a = 0; a < n; ++a) {
            const float* s = sigma + a * hands;
            for (size_t h = 0; h < hands; ++h) reach[h] = opponent_reach[h] * s[h];
            traverse(scratch, node.children[a], world, traverser, reach, own_reach, child_values, best_response, update);
            for (size_t h = 0; h < hands; ++h) values[h] += child_values[h];
        }
        scratch.top = mark;
        return;
    }

    node_strategy(node, world, sigma, !update, false);
    float* action_values = scratch.take(n * hands);
    for (size_t a = 0; a < n; ++a) {
        const float* s = sigma + a * hands;
        if (!best_response) {
            for (size_t h = 0; h < hands; ++h) reach[h] = own_reach[h] * s[h];
        }
        traverse(scratch, node.children[a], world, traverser, opponent_reach, best_response ? own_reach : reach, action_values + a * hands,
                 best_response, update);
    }
    if (best_response) {
        std::copy(action_values, action_values + hands, values);
        for (size_t a = 1; a < n; ++a) {
            const float* row = action_values + a * hands;
            for (size_t h = 0; h < hands; ++h) values[h] = std::max(values[h], row[h]);
        }
        scratch.top = mark;
        return;
    }
    std::fill(values, values + hands, 0.0f);
    for (size_t a = 0; a < n; ++a) {
        const float *s = sigma + a * hands, *row = action_values + a * hands;
        for (size_t h = 0; h < hands; ++h) values[h] += s[h] * row[h];
    }
    if (update && stage_ != Stage::Collect) {
        float* regret = regret_.data() + slot(node, world);
        const float weight = static_cast<float>(iterations_ + 1);  // later iterations count for more
        const bool averaged = later_average_ || !(node.river && root_street_ == 2);
        for (size_t a = 0; a < n; ++a) {
            const float *s = sigma + a * hands, *row = action_values + a * hands;
            float* r = regret + a * hands;
            // CFR+: regrets never go below zero.
            for (size_t h = 0; h < hands; ++h) r[h] = std::max(0.0f, r[h] + row[h] - values[h]);
            if (!averaged) continue;
            float* avg = average_.data() + slot(node, world) + a * hands;
            for (size_t h = 0; h < hands; ++h) avg[h] += weight * own_reach[h] * s[h];
        }
    }
    scratch.top = mark;
}

// One pass over the whole subgame for `traverser`.
//
// On the river that is a single walk of the tree. From the turn, every place
// where the river card comes leads to 48 separate rivers, and the work is
// nearly all in them. So the pass has three stages:
//   Collect: walk the turn's part of the tree and note, at each place the
//            river card comes, the ranges both players arrive with;
//   Rivers:  each thread takes a river card and works through every such
//            place for that card; then each place's values are averaged
//            over the cards;
//   Combine: walk the turn's part again, now with those values to hand, and
//            update the turn's regrets.
// Threads are handed work twice per pass, not at every place the card comes.
void Subgame::pass(int traverser, float* values, bool best_response, bool update) {
    const float *opponent = reach_[1 - traverser].data(), *own = reach_[traverser].data();
    Scratch& scratch = scratch_[0];
    if (root_street_ == 3) return traverse(scratch, 0, 0, traverser, opponent, own, values, best_response, update);

    const size_t hands = static_cast<size_t>(levels_[0].size);
    using Clock = std::chrono::steady_clock;
    auto lap = [this, last = Clock::now()](int stage) mutable {
        const auto now = Clock::now();
        stage_seconds_[static_cast<size_t>(stage)] += std::chrono::duration<double>(now - last).count();
        last = now;
    };
    pending_.clear();
    pending_reach_.clear();
    stage_ = Stage::Collect;
    traverse(scratch, 0, 0, traverser, opponent, own, values, best_response, update);
    lap(0);

    stage_ = Stage::Rivers;
    const size_t places = pending_.size();
    const int count = static_cast<int>(river_cards_.size());
    results_.resize(places * static_cast<size_t>(count) * world_stride_);
    pending_values_.resize(places * hands);
    const auto river = [&](int k, int thread) {
        Scratch& mine = scratch_[static_cast<size_t>(thread)];
        const size_t top = mine.top;
        const int card = river_cards_[static_cast<size_t>(k)];
        const Level& level = levels_[static_cast<size_t>(card) + 1];
        const size_t n = static_cast<size_t>(level.size);
        float* q = mine.take(n);
        float* mine_reach = mine.take(n);
        for (size_t e = 0; e < places; ++e) {
            const Node& node = nodes_[static_cast<size_t>(pending_[e])];
            const float* theirs = pending_reach_.data() + e * 2 * hands;
            for (size_t i = 0; i < n; ++i) q[i] = theirs[level.parent[i]], mine_reach[i] = theirs[hands + level.parent[i]];
            float* out = results_.data() + (e * static_cast<size_t>(count) + static_cast<size_t>(k)) * world_stride_;
            if (node.kind == Kind::Showdown) showdown(level, node.amount, q, out);
            else traverse(mine, node.children[0], card, traverser, q, mine_reach, out, best_response, update);
        }
        mine.top = top;
    };
    if (places > 0) pool_->run(count, river, true);
    lap(1);
    // Each hand's value at a place is its average over the river cards,
    // summed in the order of the cards.
    const auto gather = [&](int e, int) {
        float* total = pending_values_.data() + static_cast<size_t>(e) * hands;
        std::fill(total, total + hands, 0.0f);
        for (int k = 0; k < count; ++k) {
            const Level& level = levels_[static_cast<size_t>(river_cards_[static_cast<size_t>(k)]) + 1];
            const float* out = results_.data() + (static_cast<size_t>(e) * static_cast<size_t>(count) + static_cast<size_t>(k)) * world_stride_;
            for (size_t i = 0; i < static_cast<size_t>(level.size); ++i) total[level.parent[i]] += kRiverChance * out[i];
        }
    };
    if (places > 0) pool_->run(static_cast<int>(places), gather);
    lap(2);

    stage_ = Stage::Combine;
    cursor_ = 0;
    traverse(scratch, 0, 0, traverser, opponent, own, values, best_response, update);
    lap(3);
    stage_ = Stage::Rivers;
}

void Subgame::solve(int iterations) {
    Scratch& scratch = scratch_[0];
    const size_t mark = scratch.top;
    float* values = scratch.take(static_cast<size_t>(levels_[0].size));
    for (int i = 0; i < iterations; ++i) {
        for (int p = 0; p < 2; ++p) pass(p, values, false, true);
        ++iterations_;
    }
    scratch.top = mark;
}

void Subgame::solve_for(double seconds, int min_iterations) {
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    while (iterations_ < min_iterations || std::chrono::duration<double>(Clock::now() - start).count() < seconds) solve(1);
}

void Subgame::strategy(int id, std::vector<float>& probability) const {
    const Node& node = nodes_[static_cast<size_t>(id)];
    assert(node.kind == Kind::Decision && !(node.river && root_street_ == 2));
    const Level& level = levels_[0];
    const size_t n = node.actions.size(), hands = static_cast<size_t>(level.size);
    std::vector<float> sigma(n * hands);
    node_strategy(node, 0, sigma.data(), true, true);
    probability.assign(kH * n, 1.0f / static_cast<float>(n));
    for (size_t h = 0; h < hands; ++h) {
        for (size_t a = 0; a < n; ++a) probability[static_cast<size_t>(level.pair[h]) * n + a] = sigma[a * hands + h];
    }
}

double Subgame::root_value(int player, bool best_response) {
    const Level& level = levels_[0];
    const size_t hands = static_cast<size_t>(level.size);
    Scratch& scratch = scratch_[0];
    const size_t mark = scratch.top;
    float* values = scratch.take(hands);
    float* compatible = scratch.take(hands);
    pass(player, values, best_response, false);
    // Average over the deals that can happen: the player's hand, and an
    // opponent hand that shares no card with it.
    fold(level, 1.0f, reach_[1 - player].data(), compatible);
    double total = 0, weight = 0;
    for (size_t h = 0; h < hands; ++h) {
        const double mine = reach_[player][h];
        total += mine * values[h];
        weight += mine * compatible[h];
    }
    scratch.top = mark;
    return weight > 0 ? total / weight : 0;
}

double Subgame::exploitability() const {
    assert(later_average_ || root_street_ == 3);  // a river subgame keeps its whole average either way
    auto* self = const_cast<Subgame*>(this);  // these passes read but do not change the solution
    // The whole subgame: what each player could gain by switching to a best
    // response, over what its own average strategy makes.
    double gain = 0;
    for (int p = 0; p < 2; ++p) gain += self->root_value(p, true) - self->root_value(p, false);
    return gain / 2 / root_pot_;
}

}  // namespace poker
