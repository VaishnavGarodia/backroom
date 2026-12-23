#include "search/multi_subgame.h"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <thread>

#include "cfr/regret_matching.h"
#include "core/hand_eval.h"

namespace poker {

namespace {

constexpr int kH = kNumHoleCardPairs;
constexpr int kBoardCards[kNumStreets] = {0, 3, 4, 5};
constexpr size_t kOffPath = ~size_t{0};

bool same(Action a, Action b) { return a.type == b.type && (a.type != ActionType::Raise || a.raise_to == b.raise_to); }

}  // namespace

void BlueprintRollout::lean(double* sigma, const std::vector<Action>& actions, int choice) {
    if (choice == 0) return;
    const ActionType favoured = choice == 1 ? ActionType::Fold : choice == 2 ? ActionType::Call : ActionType::Raise;
    double total = 0;
    for (size_t a = 0; a < actions.size(); ++a) {
        if (actions[a].type == favoured) sigma[a] *= 5;
        total += sigma[a];
    }
    if (total <= 0) return;
    for (size_t a = 0; a < actions.size(); ++a) sigma[a] /= total;
}

double BlueprintRollout::value(const Leaf& leaf, const SampledDeal& deal, const uint8_t* choice, int seat, Rng& rng, HandState& scratch,
                               std::vector<Action>& actions, const std::atomic<bool>* stop) const {
    // No place in the blueprint: the hand is taken to be checked down from here.
    if (leaf.decision < 0) return settle(leaf.committed.data(), leaf.folded, deal.strength.data(), leaf.players, seat);
    const BlueprintFile& blueprint = player_.blueprint();
    scratch = leaf.abstract;
    int at = leaf.decision;
    double sigma[16];
    while (!scratch.is_terminal() && at >= 0) {
        if (stop && stop->load(std::memory_order_relaxed)) return 0;
        const int actor = leaf.abstract_to_real[static_cast<size_t>(scratch.player_to_act())];
        // Leaves are only projected once every absent seat has folded.
        assert(actor >= 0 && actor < leaf.players);
        player_.menu().actions(scratch, actions);
        const BlueprintFile::Decision& decision = blueprint.decision(at);
        blueprint.strategy(decision, deal.bucket[static_cast<size_t>(actor)][static_cast<size_t>(scratch.street())], sigma);
        lean(sigma, actions, choice[actor]);
        const int a = sample_action(sigma, decision.num_actions, rng.uniform());
        scratch.apply(actions[static_cast<size_t>(a)]);
        at = decision.child[a];
    }
    int committed[kMaxSeats];
    uint32_t strength[kMaxSeats]{};
    for (int i = 0; i < scratch.num_players(); ++i) committed[i] = scratch.committed(i);
    for (int i = 0; i < leaf.players; ++i) strength[leaf.real_to_abstract[static_cast<size_t>(i)]] = deal.strength[static_cast<size_t>(i)];
    const int abstract_seat = leaf.real_to_abstract[static_cast<size_t>(seat)];
    const double won = settle(committed, scratch.folded_mask(), strength, scratch.num_players(), abstract_seat);
    // The blueprint's hand may hold a different pot from the real one. What
    // the seat gets back from here on is scaled to the real pot; what it had
    // already put in is the real amount.
    return -leaf.committed[static_cast<size_t>(seat)] + leaf.scale * (won + leaf.abstract.committed(abstract_seat));
}

MultiSubgame::MultiSubgame(const HandState& root, const Card* board, int board_cards, const BetMenu& menu, const BlueprintPlayer& blueprint,
                           const std::vector<Range>& ranges, const std::vector<Action>& path, const Options& options,
                           const BlueprintPlayer::Hand* at_root, const SubgameBuckets* own_buckets)
    : menu_(menu), rollout_(blueprint), own_buckets_(own_buckets), options_(options), path_(path), root_street_(root.street()), num_seats_(root.num_players()),
      board_cards_(board_cards), root_(root) {
    assert(!root.is_terminal() && board_cards == kBoardCards[root.street()]);
    for (int i = 0; i < board_cards; ++i) {
        board_[static_cast<size_t>(i)] = board[i];
        board_mask_ |= 1ull << board[i];
    }
    const auto& pairs = hole_pairs();
    cumulative_.resize(static_cast<size_t>(num_seats_));
    for (int seat = 0; seat < num_seats_; ++seat) {
        if (root.has_folded(seat)) continue;
        seats_.push_back(seat);
        const Range& range = ranges[static_cast<size_t>(seat)];
        const float top = *std::max_element(range.begin(), range.end());
        std::vector<float>& running = cumulative_[static_cast<size_t>(seat)];
        running.resize(kH);
        double total = 0;
        for (int h = 0; h < kH; ++h) {
            const auto& pair = pairs[static_cast<size_t>(h)];
            const bool blocked = (board_mask_ >> pair[0] & 1) || (board_mask_ >> pair[1] & 1);
            if (!blocked) total += top > 0 ? std::max(range[static_cast<size_t>(h)] / top, options_.range_floor) : 1.0f;
            running[static_cast<size_t>(h)] = static_cast<float>(total);
        }
    }

    // Before the flop a hand's suits do not matter beyond whether they match:
    // the 1,326 hands are 169 kinds, and hands of a kind share their numbers.
    // Nothing is lost and each number is visited eight times as often.
    if (root_street_ == 0) {
        kind_.resize(kH);
        for (int h = 0; h < kH; ++h) {
            const auto& pair = pairs[static_cast<size_t>(h)];
            const int high = std::max(rank_of(pair[0]), rank_of(pair[1])), low = std::min(rank_of(pair[0]), rank_of(pair[1]));
            kind_[static_cast<size_t>(h)] = static_cast<int16_t>(suit_of(pair[0]) == suit_of(pair[1]) ? high * 13 + low : low * 13 + high);
        }
    }
    build(root, 0, at_root, false);
    size_t total = 0;
    for (Node& node : nodes_) {
        if (node.kind != Kind::Decision) continue;
        node.offset = total;
        total += static_cast<size_t>(node.infos) * node.actions.size();
    }
    for (LeafNode& leaf : leaves_) {
        leaf.offset = total;
        total += leaf.seats.size() * static_cast<size_t>(kH) * kContinuations;
    }
    regret_.assign(total, 0.0f);
    average_.assign(total, 0.0f);
}

int MultiSubgame::add_leaf(const HandState& state, const BlueprintPlayer::Hand* blueprint) {
    leaves_.emplace_back(blueprint ? blueprint->abstract() : state);
    LeafNode& leaf = leaves_.back();
    BlueprintRollout::Leaf& where = leaf.where;
    where.players = state.num_players();
    where.folded = state.folded_mask();
    for (int i = 0; i < where.players; ++i) {
        where.committed[static_cast<size_t>(i)] = state.committed(i);
        if (!state.has_folded(i)) leaf.seats.push_back(i);
    }
    // The blueprint can only play the hand on if it agrees about who is
    // still in, as well as about the round and whose turn it is.
    bool same_players = blueprint != nullptr;
    if (blueprint) {
        for (int real = 0; real < where.players; ++real) {
            const int mapped = blueprint->abstract_seat(real);
            where.real_to_abstract[static_cast<size_t>(real)] = mapped;
            same_players &= state.has_folded(real) == where.abstract.has_folded(mapped);
        }
        for (int mapped = 0; mapped < where.abstract.num_players(); ++mapped) {
            const int real = blueprint->real_seat(mapped);
            where.abstract_to_real[static_cast<size_t>(mapped)] = real;
            if (real < 0 && !where.abstract.has_folded(mapped)) same_players = false;
        }
    }
    if (blueprint && blueprint->decision() >= 0 && !where.abstract.is_terminal() && same_players && where.abstract.pot() > 0) {
        where.decision = blueprint->decision();
        where.scale = static_cast<double>(state.pot()) / where.abstract.pot();
    }
    return static_cast<int>(leaves_.size()) - 1;
}

int MultiSubgame::build(const HandState& state, size_t depth, const BlueprintPlayer::Hand* blueprint, bool raised) {
    const int id = static_cast<int>(nodes_.size());
    nodes_.emplace_back();
    if (state.is_terminal()) {
        Terminal terminal;
        terminal.folded = state.folded_mask();
        for (int i = 0; i < num_seats_; ++i) terminal.committed[static_cast<size_t>(i)] = state.committed(i);
        Node& node = nodes_[static_cast<size_t>(id)];
        node.kind = state.is_showdown() ? Kind::Showdown : Kind::Won;
        node.payload = static_cast<int>(terminals_.size());
        terminals_.push_back(terminal);
        return id;
    }
    if (depth == kOffPath) {
        const bool round_over = state.street() != root_street_;
        const bool enough_raises = options_.leaf_after_raises > 0 && raised && !round_over &&
                                   state.raises_this_street() >= options_.leaf_after_raises;
        if ((options_.leaf_at_round_end && round_over) || enough_raises) {
            const int leaf = add_leaf(state, blueprint);
            Node& node = nodes_[static_cast<size_t>(id)];
            node.kind = Kind::Leaf;
            node.payload = leaf;
            return id;
        }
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
        path_chain_.push_back(id);
    }
    {
        Node& node = nodes_[static_cast<size_t>(id)];
        node.kind = Kind::Decision;
        node.player = static_cast<uint8_t>(state.player_to_act());
        node.street = static_cast<uint8_t>(state.street());
        node.forced = forced;
        node.infos = node.street == root_street_ ? kH
                     : own_buckets_ ? own_buckets_->num_buckets(node.street) : rollout_.player().buckets().num_buckets(node.street);
        node.committed = state.committed(node.player);
        node.actions = actions;
        if (forced >= 0 && node.player == options_.hero) {
            for (const Frozen& frozen : options_.frozen) {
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
    std::vector<int> children;
    const bool before_the_decision = depth != kOffPath && depth < path_.size();
    for (size_t a = 0; a < actions.size(); ++a) {
        HandState next = state;
        next.apply(actions[a]);
        const size_t next_depth = static_cast<int>(a) == forced ? depth + 1 : kOffPath;
        const bool is_raise = actions[a].type == ActionType::Raise;
        if (options_.leaf_off_path && before_the_decision && static_cast<int>(a) != forced && !next.is_terminal()) {
            // A line that was not taken: stop here and let the blueprint say what it was worth.
            const int child = static_cast<int>(nodes_.size());
            nodes_.emplace_back();
            int leaf;
            if (blueprint) {
                BlueprintPlayer::Hand moved = *blueprint;
                moved.observe_nearest(actions[a]);
                leaf = add_leaf(next, &moved);
            } else {
                leaf = add_leaf(next, nullptr);
            }
            nodes_[static_cast<size_t>(child)].kind = Kind::Leaf;
            nodes_[static_cast<size_t>(child)].payload = leaf;
            children.push_back(child);
            continue;
        }
        if (blueprint) {
            BlueprintPlayer::Hand moved = *blueprint;
            moved.observe_nearest(actions[a]);
            children.push_back(build(next, next_depth, &moved, is_raise));
        } else {
            children.push_back(build(next, next_depth, nullptr, is_raise));
        }
    }
    nodes_[static_cast<size_t>(id)].children = std::move(children);
    return id;
}

int MultiSubgame::action_index(int node, Action action) const {
    const std::vector<Action>& actions = nodes_[static_cast<size_t>(node)].actions;
    for (size_t a = 0; a < actions.size(); ++a) {
        if (same(actions[a], action)) return static_cast<int>(a);
    }
    return -1;
}

int MultiSubgame::child_decision(int node, int action) const {
    const Node& parent = nodes_[static_cast<size_t>(node)];
    const int child = parent.children[static_cast<size_t>(action)];
    const Node& next = nodes_[static_cast<size_t>(child)];
    return next.kind == Kind::Decision && next.street == parent.street ? child : -1;
}

// A hand for every player still in, from its range, and the rest of the
// board. Hands that share a card are dealt again.
bool MultiSubgame::deal(Worker& worker, int traverser) const {
    SampledDeal& d = worker.deal;
    const auto& pairs = hole_pairs();
    const bool focus = traverser == options_.hero && options_.hero_pair >= 0 && worker.rng.uniform() < options_.hero_focus;
    uint64_t used = 0;
    bool dealt = false;
    for (int attempt = 0; attempt < 200 && !dealt; ++attempt) {
        used = board_mask_;
        dealt = true;
        for (const int seat : seats_) {
            int h;
            if (focus && seat == traverser) {
                h = options_.hero_pair;
            } else {
                const std::vector<float>& running = cumulative_[static_cast<size_t>(seat)];
                const float u = static_cast<float>(worker.rng.uniform()) * running.back();
                h = static_cast<int>(std::upper_bound(running.begin(), running.end(), u) - running.begin());
                if (h >= kH) h = kH - 1;
            }
            const auto& pair = pairs[static_cast<size_t>(h)];
            if ((used >> pair[0] & 1) || (used >> pair[1] & 1)) {
                dealt = false;
                break;
            }
            used |= 1ull << pair[0] | 1ull << pair[1];
            d.pair[static_cast<size_t>(seat)] = static_cast<uint16_t>(h);
            d.hole[static_cast<size_t>(seat)] = pair;
        }
    }
    if (!dealt) return false;
    d.board = board_;
    for (int i = board_cards_; i < 5; ++i) {
        Card c;
        do c = static_cast<Card>(worker.rng.below(kNumCards)); while (used >> c & 1);
        used |= 1ull << c;
        d.board[static_cast<size_t>(i)] = c;
    }
    Card cards[7];
    std::copy(d.board.begin(), d.board.end(), cards + 2);
    const Bucketer& buckets = rollout_.player().buckets();
    // Buckets are read on the rounds after the first, and on the first too
    // when a depth limit can fall inside it.
    const int first_bucketed = leaves_.empty() ? root_street_ + 1 : root_street_;
    for (const int seat : seats_) {
        const auto& hole = d.hole[static_cast<size_t>(seat)];
        cards[0] = hole[0], cards[1] = hole[1];
        d.strength[static_cast<size_t>(seat)] = evaluate(cards, 7);
        // The blueprint's buckets are needed to play a hand out from a depth
        // limit, and to tell hands apart when the search has none of its own.
        if (!leaves_.empty() || !own_buckets_) {
            for (int street = first_bucketed; street < kNumStreets; ++street) {
                d.bucket[static_cast<size_t>(seat)][static_cast<size_t>(street)] = static_cast<int16_t>(buckets.bucket(street, hole.data(), d.board.data()));
            }
        }
        for (int street = root_street_ + 1; street < kNumStreets; ++street) {
            d.info[static_cast<size_t>(seat)][static_cast<size_t>(street)] =
                own_buckets_ ? static_cast<int16_t>(own_buckets_->bucket(street, d.pair[static_cast<size_t>(seat)], d.board.data()))
                             : d.bucket[static_cast<size_t>(seat)][static_cast<size_t>(street)];
        }
    }
    return true;
}

void MultiSubgame::node_sigma(const Node& node, int info, bool hero_hand, double* sigma) const {
    const size_t n = node.actions.size();
    if (hero_hand && node.frozen >= 0) {
        const std::vector<float>& played = frozen_[static_cast<size_t>(node.frozen)];
        for (size_t a = 0; a < n; ++a) sigma[a] = played[a];
        return;
    }
    const float* regret = regret_.data() + node.offset + static_cast<size_t>(info) * n;
    double total = 0;
    for (size_t a = 0; a < n; ++a) total += sigma[a] = regret[a] > 0 ? regret[a] : 0.0;
    for (size_t a = 0; a < n; ++a) sigma[a] = total > 0 ? sigma[a] / total : 1.0 / static_cast<double>(n);
}

// The depth limit: every player still in picks a continuation strategy for
// the hand it holds, the traverser tries all four, and the hand is played
// out with the blueprint.
double MultiSubgame::leaf_value(Worker& worker, const Node& node, int traverser, float weight, double own_reach, bool others_average) {
    // Playing a hand out reads the blueprint, which for a large one means
    // the disk; a single pass can take a long time (a minute, on a disk
    // that is busy: SearchHand::Settings::preflop_min_passes). Once the
    // time is up a pass is dropped where it stands, at its next read, and
    // nothing it had worked out so far is written down.
    if (worker.timed && passes_.load() >= worker.until && std::chrono::steady_clock::now() >= worker.deadline) {
        worker.dropped = true;
        return 0;
    }
    const std::atomic<bool>* stop = worker.timed ? &time_up_ : nullptr;
    const LeafNode& leaf = leaves_[static_cast<size_t>(node.payload)];
    const SampledDeal& d = worker.deal;
    uint8_t choice[kMaxSeats] = {};
    if (leaf.where.decision < 0) return rollout_.value(leaf.where, d, choice, traverser, worker.rng, worker.scratch, worker.actions);
    float* mine = nullptr;
    double sigma[kContinuations];
    const auto strategy = [&](const float* regret) {
        double total = 0;
        for (int k = 0; k < kContinuations; ++k) total += sigma[k] = regret[k] > 0 ? regret[k] : 0.0;
        for (int k = 0; k < kContinuations; ++k) sigma[k] = total > 0 ? sigma[k] / total : 1.0 / kContinuations;
    };
    for (size_t s = 0; s < leaf.seats.size(); ++s) {
        const int seat = leaf.seats[s];
        const size_t at = leaf.offset + (s * kH + static_cast<size_t>(first_info(d.pair[static_cast<size_t>(seat)]))) * kContinuations;
        if (seat == traverser) {
            mine = regret_.data() + at;
            continue;
        }
        strategy(regret_.data() + at);
        if (others_average) {
            float* average = average_.data() + at;
            for (int k = 0; k < kContinuations; ++k) average[k] += weight * static_cast<float>(sigma[k]);
        }
        choice[seat] = static_cast<uint8_t>(sample_action(sigma, kContinuations, worker.rng.uniform()));
    }
    assert(mine);
    // The same luck for each of the traverser's four choices, so that they
    // differ only by the choice.
    const uint64_t luck = worker.rng.next();
    double value[kContinuations];
    for (int k = 0; k < kContinuations; ++k) {
        choice[traverser] = static_cast<uint8_t>(k);
        Rng rng(luck);
        value[k] = rollout_.value(leaf.where, d, choice, traverser, rng, worker.scratch, worker.actions, stop);
        if (stop && stop->load(std::memory_order_relaxed)) {
            worker.dropped = true;
            return 0;
        }
    }
    strategy(mine);
    {
        float* average = average_.data() + (mine - regret_.data());
        const float share = weight * static_cast<float>(own_reach);
        for (int k = 0; k < kContinuations; ++k) average[k] += share * static_cast<float>(sigma[k]);
    }
    double expected = 0;
    for (int k = 0; k < kContinuations; ++k) expected += sigma[k] * value[k];
    for (int k = 0; k < kContinuations; ++k) mine[k] += weight * static_cast<float>(value[k] - expected);
    return expected;
}

// One walk of external-sampling Monte Carlo CFR for `traverser`: all of its
// actions are tried, every other player's action is drawn from that player's
// current strategy. Returns what the traverser wins or loses over the hand.
double MultiSubgame::traverse(Worker& worker, int id, int traverser, float weight, double own_reach, bool others_average) {
    const Node& node = nodes_[static_cast<size_t>(id)];
    const SampledDeal& d = worker.deal;
    if (node.kind == Kind::Won || node.kind == Kind::Showdown) {
        const Terminal& end = terminals_[static_cast<size_t>(node.payload)];
        return settle(end.committed.data(), end.folded, d.strength.data(), num_seats_, traverser);
    }
    if (node.kind == Kind::Leaf) return leaf_value(worker, node, traverser, weight, own_reach, others_average);

    const int actor = node.player;
    const size_t n = node.actions.size();
    const int info = node.street == root_street_ ? first_info(d.pair[static_cast<size_t>(actor)])
                                                 : d.info[static_cast<size_t>(actor)][node.street];
    const bool hero_hand = actor == options_.hero && d.pair[static_cast<size_t>(actor)] == options_.hero_pair;
    double sigma[16];
    node_sigma(node, info, hero_hand, sigma);
    if (actor != traverser) {
        if (others_average) {
            float* average = average_.data() + node.offset + static_cast<size_t>(info) * n;
            for (size_t a = 0; a < n; ++a) average[a] += weight * static_cast<float>(sigma[a]);
        }
        const int a = sample_action(sigma, static_cast<int>(n), worker.rng.uniform());
        return traverse(worker, node.children[static_cast<size_t>(a)], traverser, weight, own_reach, others_average);
    }
    double value[16];
    double expected = 0;
    for (size_t a = 0; a < n; ++a) {
        // A fold costs what is already in; the rest of the hand need not be played.
        value[a] = node.actions[a].type == ActionType::Fold ? -static_cast<double>(node.committed)
                                                            : traverse(worker, node.children[a], traverser, weight, own_reach * sigma[a], others_average);
        expected += sigma[a] * value[a];
    }
    if (worker.dropped) return 0;
    // The average strategy is also added to here, weighted by how likely
    // this hand was to come this far by its own choices. It is the same
    // quantity the sampled visits at the other players' turns estimate, so
    // the two add up, and every pass now tells the average something about
    // the hand it dealt the traverser.
    {
        float* average = average_.data() + node.offset + static_cast<size_t>(info) * n;
        const float share = weight * static_cast<float>(own_reach);
        for (size_t a = 0; a < n; ++a) average[a] += share * static_cast<float>(sigma[a]);
    }
    if (!(hero_hand && node.frozen >= 0)) {
        float* regret = regret_.data() + node.offset + static_cast<size_t>(info) * n;
        for (size_t a = 0; a < n; ++a) regret[a] += weight * static_cast<float>(value[a] - expected);
    }
    return expected;
}

// A pass that starts at the decision in hand. The actions really taken are
// followed from the root; each one another player took scales what is
// learned below by how likely that player's sampled hand was to take it,
// which is the weight those hands carry in the traverser's regrets anyway.
// Sampling the same actions by chance would get here only as often as the
// solution makes them, and learn nothing the rest of the time.
void MultiSubgame::pass_from_the_decision(Worker& worker, int traverser, float weight) {
    const SampledDeal& d = worker.deal;
    double others = 1, own = 1;
    double sigma[16];
    for (const int id : path_chain_) {
        const Node& node = nodes_[static_cast<size_t>(id)];
        const int actor = node.player;
        if (actor == traverser && node.actions[static_cast<size_t>(node.forced)].type == ActionType::Fold) return;  // out of the hand
        const int info = node.street == root_street_ ? first_info(d.pair[static_cast<size_t>(actor)]) : d.info[static_cast<size_t>(actor)][node.street];
        node_sigma(node, info, actor == options_.hero && d.pair[static_cast<size_t>(actor)] == options_.hero_pair, sigma);
        (actor == traverser ? own : others) *= sigma[node.forced];
        if (others <= 0) return;  // these hands would not have come this way: nothing to learn from them
    }
    traverse(worker, path_node_, traverser, weight * static_cast<float>(others), own, false);
}

void MultiSubgame::run(Worker& worker, int64_t until, double seconds) {
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    worker.timed = seconds > 0;
    worker.until = until;
    worker.deadline = start + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(seconds));
    worker.dropped = false;
    for (int64_t done = 0;; ++done) {
        if (seconds > 0) {
            if (done % 16 == 0 && passes_.load() >= until && std::chrono::duration<double>(Clock::now() - start).count() >= seconds) return;
        } else if (passes_.load() >= until) {
            return;
        }
        const int64_t pass = passes_.fetch_add(1);
        const float weight = static_cast<float>(pass + 1);  // linear weighting: later passes count for more
        for (const int seat : seats_) {
            if (!deal(worker, seat)) continue;
            if (path_node_ > 0 && !path_chain_.empty() && worker.rng.uniform() < options_.path_focus) pass_from_the_decision(worker, seat, weight);
            else traverse(worker, 0, seat, weight, 1.0);
            if (worker.dropped) return;
        }
    }
}

void MultiSubgame::solve(int64_t passes) {
    const int64_t until = passes_.load() + passes;
    const int threads = std::max(1, options_.threads);
    std::vector<Worker> workers;
    for (int t = 0; t < threads; ++t) workers.emplace_back(options_.seed + static_cast<uint64_t>(passes_.load()), static_cast<uint64_t>(t), root_);
    std::vector<std::thread> running;
    for (int t = 1; t < threads; ++t) running.emplace_back([&, t] { run(workers[static_cast<size_t>(t)], until, 0); });
    run(workers[0], until, 0);
    for (std::thread& thread : running) thread.join();
}

void MultiSubgame::solve_for(double seconds, int64_t min_passes) {
    const int64_t until = passes_.load() + min_passes;
    const int threads = std::max(1, options_.threads);
    std::vector<Worker> workers;
    for (int t = 0; t < threads; ++t) workers.emplace_back(options_.seed + static_cast<uint64_t>(passes_.load()), static_cast<uint64_t>(t), root_);
    // A worker that is waiting on the disk cannot look at the clock. One
    // more thread does that for all of them: when the time is up and the
    // least number of passes is made, it says so, and every pass in hand
    // stops at its next read.
    time_up_.store(false);
    std::mutex mutex;
    std::condition_variable wake;
    bool finished = false;
    std::thread clock([&] {
        std::unique_lock<std::mutex> lock(mutex);
        if (wake.wait_for(lock, std::chrono::duration<double>(seconds), [&] { return finished; })) return;
        while (!finished && passes_.load() < until) wake.wait_for(lock, std::chrono::milliseconds(5));
        if (!finished) time_up_.store(true);
    });
    std::vector<std::thread> running;
    for (int t = 1; t < threads; ++t) running.emplace_back([&, t] { run(workers[static_cast<size_t>(t)], until, seconds); });
    run(workers[0], until, seconds);
    for (std::thread& thread : running) thread.join();
    {
        std::lock_guard<std::mutex> lock(mutex);
        finished = true;
    }
    wake.notify_one();
    clock.join();
    time_up_.store(false);
}

void MultiSubgame::current_strategy(int id, int pair, double* sigma) const {
    const Node& node = nodes_[static_cast<size_t>(id)];
    assert(node.kind == Kind::Decision && node.street == root_street_);
    node_sigma(node, first_info(pair), node.player == options_.hero && pair == options_.hero_pair, sigma);
}

void MultiSubgame::average_strategy(int id, std::vector<float>& probability) const {
    const Node& node = nodes_[static_cast<size_t>(id)];
    assert(node.kind == Kind::Decision && node.street == root_street_);
    const size_t n = node.actions.size();
    probability.assign(static_cast<size_t>(kH) * n, 1.0f / static_cast<float>(n));
    for (int h = 0; h < kH; ++h) {
        const float* average = average_.data() + node.offset + static_cast<size_t>(first_info(h)) * n;
        float total = 0;
        for (size_t a = 0; a < n; ++a) total += average[a];
        if (total <= 0) continue;
        for (size_t a = 0; a < n; ++a) probability[static_cast<size_t>(h) * n + a] = average[a] / total;
    }
}

}  // namespace poker
