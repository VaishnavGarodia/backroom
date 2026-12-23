#include "search/vector_subgame.h"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <thread>

#include "core/hand_eval.h"

namespace poker {

namespace {

constexpr int kH = kNumHoleCardPairs;
constexpr int kBoardCards[kNumStreets] = {0, 3, 4, 5};
constexpr size_t kOffPath = ~size_t{0};

bool same(Action a, Action b) { return a.type == b.type && (a.type != ActionType::Raise || a.raise_to == b.raise_to); }

}  // namespace

VectorSubgame::VectorSubgame(const HandState& root, const Card* board, int board_cards, const BetMenu& menu, const Bucketer& buckets,
                             const std::vector<Range>& ranges, const std::vector<Action>& path, const SearchOptions& options,
                             const SubgameBuckets* own_buckets)
    : menu_(menu), buckets_(buckets), own_buckets_(own_buckets), options_(options), path_(path), root_street_(root.street()), num_seats_(root.num_players()),
      board_cards_(board_cards) {
    assert(!root.is_terminal() && board_cards == kBoardCards[root.street()]);
    for (int i = 0; i < board_cards; ++i) {
        board_[static_cast<size_t>(i)] = board[i];
        board_mask_ |= 1ull << board[i];
    }
    const auto& pairs = hole_pairs();
    ranges_.assign(static_cast<size_t>(num_seats_) * kH, 0.0f);
    for (int seat = 0; seat < num_seats_; ++seat) {
        if (root.has_folded(seat)) continue;
        seats_.push_back(seat);
        const Range& range = ranges[static_cast<size_t>(seat)];
        const float top = *std::max_element(range.begin(), range.end());
        float* mine = ranges_.data() + static_cast<size_t>(seat) * kH;
        for (int h = 0; h < kH; ++h) {
            const auto& pair = pairs[static_cast<size_t>(h)];
            if ((board_mask_ >> pair[0] & 1) || (board_mask_ >> pair[1] & 1)) continue;
            mine[h] = top > 0 ? std::max(range[static_cast<size_t>(h)] / top, options_.range_floor) : 1.0f;
        }
    }
    build(root, 0, 1);
    size_t total = 0;
    for (Node& node : nodes_) {
        if (node.kind != Kind::Decision) continue;
        node.offset = total;
        total += static_cast<size_t>(node.infos) * node.actions.size();
    }
    regret_.assign(total, 0.0f);
    average_.assign(total, 0.0f);
}

int VectorSubgame::build(const HandState& state, size_t depth, int level) {
    const int id = static_cast<int>(nodes_.size());
    nodes_.emplace_back();
    depth_ = std::max(depth_, level);
    if (state.is_terminal()) {
        Terminal terminal;
        terminal.folded = state.folded_mask();
        terminal.pot = state.pot();
        for (int i = 0; i < num_seats_; ++i) terminal.committed[static_cast<size_t>(i)] = state.committed(i);
        Node& node = nodes_[static_cast<size_t>(id)];
        node.kind = state.is_showdown() ? Kind::Showdown : Kind::Won;
        node.payload = static_cast<int>(terminals_.size());
        terminals_.push_back(terminal);
        return id;
    }
    std::vector<Action> actions;
    menu_.actions(state, actions);
    int forced = -1;
    if (depth != kOffPath && depth == path_.size()) path_node_ = id;
    if (depth != kOffPath && depth < path_.size()) {
        // The action really taken here: make sure the tree has it.
        const Action taken = path_[depth];
        auto found = std::find_if(actions.begin(), actions.end(), [&](const Action& a) { return same(a, taken); });
        if (found == actions.end()) {
            found = actions.insert(std::find_if(actions.begin(), actions.end(), [&](const Action& a) {
                return a.type == ActionType::Raise && a.raise_to > taken.raise_to; }), taken);
        }
        forced = static_cast<int>(found - actions.begin());
    }
    {
        Node& node = nodes_[static_cast<size_t>(id)];
        node.kind = Kind::Decision;
        node.player = static_cast<uint8_t>(state.player_to_act());
        node.street = static_cast<uint8_t>(state.street());
        node.forced = forced;
        node.infos = node.street == root_street_ ? kH : own_buckets_ ? own_buckets_->num_buckets(node.street) : buckets_.num_buckets(node.street);
        node.committed = state.committed(node.player);
        node.actions = actions;
        if (forced >= 0 && node.player == options_.hero) {
            for (const FrozenDecision& frozen : options_.frozen) {
                if (frozen.depth != depth) continue;
                std::vector<float> probability(actions.size(), 0.0f);
                float total = 0;
                for (const auto& [action, p] : frozen.played) {
                    for (size_t a = 0; a < actions.size(); ++a) {
                        if (same(actions[a], action)) probability[a] = p, total += p;
                    }
                }
                if (total <= 0) continue;
                for (float& p : probability) p /= total;
                node.frozen = static_cast<int16_t>(frozen_.size());
                frozen_.push_back(std::move(probability));
            }
        }
    }
    ++decisions_;
    most_actions_ = std::max(most_actions_, actions.size());
    std::vector<int> children;
    for (size_t a = 0; a < actions.size(); ++a) {
        HandState next = state;
        next.apply(actions[a]);
        children.push_back(build(next, static_cast<int>(a) == forced ? depth + 1 : kOffPath, level + 1));
    }
    nodes_[static_cast<size_t>(id)].children = std::move(children);
    return id;
}

int VectorSubgame::action_index(int node, Action action) const {
    const std::vector<Action>& actions = nodes_[static_cast<size_t>(node)].actions;
    for (size_t a = 0; a < actions.size(); ++a) {
        if (same(actions[a], action)) return static_cast<int>(a);
    }
    return -1;
}

int VectorSubgame::child_decision(int node, int action) const {
    const Node& parent = nodes_[static_cast<size_t>(node)];
    const int child = parent.children[static_cast<size_t>(action)];
    const Node& next = nodes_[static_cast<size_t>(child)];
    return next.kind == Kind::Decision && next.street == parent.street ? child : -1;
}

// The rest of the board, and everything that follows from it: which hands
// are still possible, how strong each is, and its bucket on the later rounds.
void VectorSubgame::deal(Worker& worker) const {
    const auto& pairs = hole_pairs();
    uint64_t used = board_mask_;
    worker.board = board_;
    for (int i = board_cards_; i < 5; ++i) {
        Card c;
        do c = static_cast<Card>(worker.rng.below(kNumCards)); while (used >> c & 1);
        used |= 1ull << c;
        worker.board[static_cast<size_t>(i)] = c;
    }
    worker.blocked.resize(kH);
    worker.strength.resize(kH);
    worker.order.clear();
    Card cards[7];
    std::copy(worker.board.begin(), worker.board.end(), cards + 2);
    for (int h = 0; h < kH; ++h) {
        const auto& pair = pairs[static_cast<size_t>(h)];
        const bool blocked = (used >> pair[0] & 1) || (used >> pair[1] & 1);
        worker.blocked[static_cast<size_t>(h)] = blocked;
        if (blocked) continue;
        cards[0] = pair[0], cards[1] = pair[1];
        worker.strength[static_cast<size_t>(h)] = evaluate(cards, 7);
        worker.order.push_back(static_cast<uint16_t>(h));
    }
    std::sort(worker.order.begin(), worker.order.end(), [&](uint16_t x, uint16_t y) { return worker.strength[x] < worker.strength[y]; });
    for (int street = root_street_ + 1; street < kNumStreets; ++street) {
        std::vector<int16_t>& bucket = worker.bucket[static_cast<size_t>(street)];
        bucket.assign(kH, 0);
        for (const uint16_t h : worker.order) {
            bucket[h] = own_buckets_ ? static_cast<int16_t>(own_buckets_->bucket(street, h, worker.board.data()))
                                     : static_cast<int16_t>(buckets_.bucket(street, pairs[h].data(), worker.board.data()));
        }
    }
    worker.reach = ranges_;
    for (const int seat : seats_) {
        float* mine = worker.reach.data() + static_cast<size_t>(seat) * kH;
        for (int h = 0; h < kH; ++h) {
            if (worker.blocked[static_cast<size_t>(h)]) mine[h] = 0;
        }
    }
}

// Regret matching for every hand at a node: sigma[action * 1326 + hand].
void VectorSubgame::node_sigma(const Worker& worker, const Node& node, float* sigma) const {
    const size_t n = node.actions.size();
    const float* regret = regret_.data() + node.offset;
    const float uniform = 1.0f / static_cast<float>(n);
    if (node.street == root_street_) {
        for (const uint16_t h : worker.order) {
            const float* row = regret + static_cast<size_t>(h) * n;
            float total = 0;
            for (size_t a = 0; a < n; ++a) total += row[a] > 0 ? row[a] : 0.0f;
            for (size_t a = 0; a < n; ++a) sigma[a * kH + h] = total > 0 ? (row[a] > 0 ? row[a] : 0.0f) / total : uniform;
        }
    } else {
        // Hands in a bucket play alike: work the bucket's strategy out once.
        const int buckets = node.infos;
        float by_bucket[16 * 1024];
        std::vector<float> large;
        float* table = by_bucket;
        if (static_cast<size_t>(buckets) * n > sizeof by_bucket / sizeof by_bucket[0]) {
            large.resize(static_cast<size_t>(buckets) * n);
            table = large.data();
        }
        for (int b = 0; b < buckets; ++b) {
            const float* row = regret + static_cast<size_t>(b) * n;
            float total = 0;
            for (size_t a = 0; a < n; ++a) total += row[a] > 0 ? row[a] : 0.0f;
            for (size_t a = 0; a < n; ++a) table[static_cast<size_t>(b) * n + a] = total > 0 ? (row[a] > 0 ? row[a] : 0.0f) / total : uniform;
        }
        const int16_t* bucket = worker.bucket[node.street].data();
        for (const uint16_t h : worker.order) {
            const float* row = table + static_cast<size_t>(bucket[h]) * n;
            for (size_t a = 0; a < n; ++a) sigma[a * kH + h] = row[a];
        }
    }
    if (node.frozen >= 0 && options_.hero_pair >= 0 && node.player == options_.hero) {
        const std::vector<float>& played = frozen_[static_cast<size_t>(node.frozen)];
        for (size_t a = 0; a < n; ++a) sigma[a * kH + static_cast<size_t>(options_.hero_pair)] = played[a];
    }
}

void VectorSubgame::compatible(const Worker& worker, const float* reach, float* out) const {
    const auto& pairs = hole_pairs();
    float total = 0;
    float by_card[kNumCards] = {};
    for (const uint16_t h : worker.order) {
        const float r = reach[h];
        total += r, by_card[pairs[h][0]] += r, by_card[pairs[h][1]] += r;
    }
    for (const uint16_t h : worker.order) out[h] = total - by_card[pairs[h][0]] - by_card[pairs[h][1]] + reach[h];
}

// For each of the traverser's hands: the product, over the other players in
// `seats`, of the weight of that player's hands sharing no card with it.
void VectorSubgame::others(Worker& worker, int traverser, const float* const* reach, uint32_t seats, float* out) const {
    const size_t mark = worker.top;
    float* one = worker.take(kH);
    for (const uint16_t h : worker.order) out[h] = 1.0f;
    for (const int seat : seats_) {
        if (seat == traverser || !(seats >> seat & 1)) continue;
        compatible(worker, reach[seat], one);
        for (const uint16_t h : worker.order) out[h] *= one[h];
    }
    worker.top = mark;
}

// A showdown between the players who have not folded. For each of the
// traverser's hands and each opponent still in: the weight of that
// opponent's weaker, equal and stronger hands, from one sweep up and one down
// the hands in order of strength. The hand wins when nobody is stronger,
// sharing the pot with whoever is equal.
void VectorSubgame::showdown(Worker& worker, const Terminal& end, int traverser, const float* const* reach, float* values) const {
    const auto& pairs = hole_pairs();
    const size_t mark = worker.top;
    const std::vector<uint16_t>& order = worker.order;
    const uint32_t* strength = worker.strength.data();
    const int mine = end.committed[static_cast<size_t>(traverser)];
    // What the traverser can win: from every player, no more than it put in itself.
    double pot = 0;
    int deepest = 0;
    uint32_t folded_seats = 0, live = 0;
    for (const int seat : seats_) {
        if (end.folded >> seat & 1) folded_seats |= 1u << seat;
        else if (seat != traverser) live |= 1u << seat, deepest = std::max(deepest, end.committed[static_cast<size_t>(seat)]);
    }
    for (int seat = 0; seat < num_seats_; ++seat) pot += std::min(end.committed[static_cast<size_t>(seat)], mine);
    const float lost = static_cast<float>(std::min(mine, deepest));

    // ways[j][hand]: weight of the opponents' hands with nobody stronger and exactly j of them equal.
    int opponents = 0;
    for (const int seat : seats_) opponents += (live >> seat & 1);
    float* ways = worker.take(static_cast<size_t>(opponents + 1) * kH);
    float* all = worker.take(kH);
    float* weaker = worker.take(kH);
    float* stronger = worker.take(kH);
    float* any = worker.take(kH);
    for (const uint16_t h : order) ways[h] = 1.0f, all[h] = 1.0f;
    int done = 0;
    for (const int seat : seats_) {
        if (!(live >> seat & 1)) continue;
        const float* q = reach[seat];
        float sum = 0;
        float by_card[kNumCards] = {};
        for (size_t i = 0; i < order.size();) {
            size_t j = i;
            while (j < order.size() && strength[order[j]] == strength[order[i]]) ++j;
            for (size_t k = i; k < j; ++k) weaker[order[k]] = sum - by_card[pairs[order[k]][0]] - by_card[pairs[order[k]][1]];
            for (size_t k = i; k < j; ++k) sum += q[order[k]], by_card[pairs[order[k]][0]] += q[order[k]], by_card[pairs[order[k]][1]] += q[order[k]];
            i = j;
        }
        sum = 0;
        std::fill(by_card, by_card + kNumCards, 0.0f);
        for (size_t i = order.size(); i > 0;) {
            size_t j = i;
            while (j > 0 && strength[order[j - 1]] == strength[order[i - 1]]) --j;
            for (size_t k = j; k < i; ++k) stronger[order[k]] = sum - by_card[pairs[order[k]][0]] - by_card[pairs[order[k]][1]];
            for (size_t k = j; k < i; ++k) sum += q[order[k]], by_card[pairs[order[k]][0]] += q[order[k]], by_card[pairs[order[k]][1]] += q[order[k]];
            i = j;
        }
        compatible(worker, q, any);
        // ways(x) *= weaker + equal * x, highest power first so nothing is overwritten early.
        for (int j = done + 1; j >= 0; --j) {
            float* to = ways + static_cast<size_t>(j) * kH;
            const float* below = j > 0 ? ways + static_cast<size_t>(j - 1) * kH : nullptr;
            for (const uint16_t h : order) {
                const float equal = any[h] - weaker[h] - stronger[h];
                to[h] = (j <= done ? to[h] * weaker[h] : 0.0f) + (below ? below[h] * equal : 0.0f);
            }
        }
        for (const uint16_t h : order) all[h] *= any[h];
        ++done;
    }
    float* gone = worker.take(kH);
    others(worker, traverser, reach, folded_seats, gone);
    for (const uint16_t h : order) {
        float won = 0, holds = 0;
        for (int j = 0; j <= opponents; ++j) {
            const float w = ways[static_cast<size_t>(j) * kH + h];
            won += w * (static_cast<float>(pot) / static_cast<float>(j + 1) - static_cast<float>(mine));
            holds += w;
        }
        values[h] = gone[h] * (won - lost * (all[h] - holds));
    }
    worker.top = mark;
}

void VectorSubgame::walk(Worker& worker, int id, int traverser, const float* const* reach, float* values, float weight) {
    const Node& node = nodes_[static_cast<size_t>(id)];
    const std::vector<uint16_t>& order = worker.order;
    uint32_t everyone = 0;
    for (const int seat : seats_) everyone |= 1u << seat;
    if (node.kind == Kind::Won) {
        const Terminal& end = terminals_[static_cast<size_t>(node.payload)];
        const int mine = end.committed[static_cast<size_t>(traverser)];
        const float amount = static_cast<float>((end.folded >> traverser & 1) ? -mine : end.pot - mine);
        others(worker, traverser, reach, everyone, values);
        for (const uint16_t h : order) values[h] *= amount;
        return;
    }
    if (node.kind == Kind::Showdown) return showdown(worker, terminals_[static_cast<size_t>(node.payload)], traverser, reach, values);

    const size_t mark = worker.top;
    const size_t n = node.actions.size();
    const int actor = node.player;
    float* sigma = worker.take(n * kH);
    node_sigma(worker, node, sigma);
    float* next = worker.take(kH);
    const float* passed[kMaxSeats];
    std::copy(reach, reach + num_seats_, passed);
    passed[actor] = next;
    const float* own = reach[actor];

    if (actor != traverser) {
        float* child = worker.take(kH);
        for (const uint16_t h : order) values[h] = 0;
        for (size_t a = 0; a < n; ++a) {
            const float* s = sigma + a * kH;
            float total = 0;
            for (const uint16_t h : order) total += next[h] = own[h] * s[h];
            if (total <= 0) continue;  // no hand of this player takes the action: nothing below it counts
            walk(worker, node.children[a], traverser, passed, child, weight);
            for (const uint16_t h : order) values[h] += child[h];
        }
        worker.top = mark;
        return;
    }

    float* action_values = worker.take(n * kH);
    for (size_t a = 0; a < n; ++a) {
        float* row = action_values + a * kH;
        if (node.actions[a].type == ActionType::Fold) {
            // A fold costs what is already in, whatever the others go on to do.
            others(worker, traverser, reach, everyone, row);
            const float cost = -static_cast<float>(node.committed);
            for (const uint16_t h : order) row[h] *= cost;
            continue;
        }
        const float* s = sigma + a * kH;
        for (const uint16_t h : order) next[h] = own[h] * s[h];
        walk(worker, node.children[a], traverser, passed, row, weight);
    }
    for (const uint16_t h : order) {
        float v = 0;
        for (size_t a = 0; a < n; ++a) v += sigma[a * kH + h] * action_values[a * kH + h];
        values[h] = v;
    }
    float* regret = regret_.data() + node.offset;
    float* average = average_.data() + node.offset;
    const bool by_hand = node.street == root_street_;
    const int16_t* bucket = by_hand ? nullptr : worker.bucket[node.street].data();
    const int held = node.frozen >= 0 && actor == options_.hero ? options_.hero_pair : -1;
    for (const uint16_t h : order) {
        const size_t info = by_hand ? h : static_cast<size_t>(bucket[h]);
        float* r = regret + info * n;
        float* avg = average + info * n;
        const float mine = own[h] * weight;
        for (size_t a = 0; a < n; ++a) {
            if (static_cast<int>(h) != held) r[a] += weight * (action_values[a * kH + h] - values[h]);
            avg[a] += mine * sigma[a * kH + h];
        }
    }
    worker.top = mark;
}

void VectorSubgame::run(Worker& worker, int64_t until, double seconds) {
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    for (;;) {
        if (passes_.load() >= until && (seconds <= 0 || std::chrono::duration<double>(Clock::now() - start).count() >= seconds)) return;
        const int64_t pass = passes_.fetch_add(1);
        const float weight = static_cast<float>(pass + 1);  // linear weighting: later passes count for more
        deal(worker);
        const float* reach[kMaxSeats] = {};
        for (const int seat : seats_) reach[seat] = worker.reach.data() + static_cast<size_t>(seat) * kH;
        for (const int seat : seats_) {
            worker.top = 0;
            float* values = worker.take(kH);
            walk(worker, 0, seat, reach, values, weight);
        }
    }
}

void VectorSubgame::solve(int64_t passes) {
    const int64_t until = passes_.load() + passes;
    const int threads = std::max(1, options_.threads);
    std::vector<Worker> workers;
    for (int t = 0; t < threads; ++t) workers.emplace_back(options_.seed + static_cast<uint64_t>(passes_.load()), static_cast<uint64_t>(t), working_floats());
    std::vector<std::thread> running;
    for (int t = 1; t < threads; ++t) running.emplace_back([&, t] { run(workers[static_cast<size_t>(t)], until, 0); });
    run(workers[0], until, 0);
    for (std::thread& thread : running) thread.join();
}

void VectorSubgame::solve_for(double seconds, int64_t min_passes) {
    const int64_t until = passes_.load() + min_passes;
    const int threads = std::max(1, options_.threads);
    std::vector<Worker> workers;
    for (int t = 0; t < threads; ++t) workers.emplace_back(options_.seed + static_cast<uint64_t>(passes_.load()), static_cast<uint64_t>(t), working_floats());
    std::vector<std::thread> running;
    for (int t = 1; t < threads; ++t) running.emplace_back([&, t] { run(workers[static_cast<size_t>(t)], until, seconds); });
    run(workers[0], until, seconds);
    for (std::thread& thread : running) thread.join();
}

std::vector<double> VectorSubgame::root_values(uint64_t seed) {
    Worker worker(seed, 0, working_floats());
    deal(worker);
    const float* reach[kMaxSeats] = {};
    for (const int seat : seats_) reach[seat] = worker.reach.data() + static_cast<size_t>(seat) * kH;
    std::vector<double> out(static_cast<size_t>(num_seats_), 0.0);
    for (const int seat : seats_) {
        worker.top = 0;
        float* values = worker.take(kH);
        walk(worker, 0, seat, reach, values, 0.0f);
        for (const uint16_t h : worker.order) out[static_cast<size_t>(seat)] += static_cast<double>(reach[seat][h]) * values[h];
    }
    return out;
}

void VectorSubgame::current_strategy(int id, int pair, double* sigma) const {
    const Node& node = nodes_[static_cast<size_t>(id)];
    assert(node.kind == Kind::Decision && node.street == root_street_);
    const size_t n = node.actions.size();
    if (node.frozen >= 0 && node.player == options_.hero && pair == options_.hero_pair) {
        for (size_t a = 0; a < n; ++a) sigma[a] = frozen_[static_cast<size_t>(node.frozen)][a];
        return;
    }
    const float* regret = regret_.data() + node.offset + static_cast<size_t>(pair) * n;
    double total = 0;
    for (size_t a = 0; a < n; ++a) total += sigma[a] = regret[a] > 0 ? regret[a] : 0.0;
    for (size_t a = 0; a < n; ++a) sigma[a] = total > 0 ? sigma[a] / total : 1.0 / static_cast<double>(n);
}

void VectorSubgame::average_strategy(int id, std::vector<float>& probability) const {
    const Node& node = nodes_[static_cast<size_t>(id)];
    assert(node.kind == Kind::Decision && node.street == root_street_);
    const size_t n = node.actions.size();
    probability.assign(static_cast<size_t>(kH) * n, 1.0f / static_cast<float>(n));
    for (int h = 0; h < kH; ++h) {
        const float* average = average_.data() + node.offset + static_cast<size_t>(h) * n;
        float total = 0;
        for (size_t a = 0; a < n; ++a) total += average[a];
        if (total <= 0) continue;
        for (size_t a = 0; a < n; ++a) probability[static_cast<size_t>(h) * n + a] = average[a] / total;
    }
}

}  // namespace poker
