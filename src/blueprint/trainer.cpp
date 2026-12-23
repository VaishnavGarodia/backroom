#include "blueprint/trainer.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <thread>

#include "cfr/regret_matching.h"
#include "core/hand_eval.h"

namespace poker {

namespace {

constexpr int kMaxActions = 16;
constexpr int kBoardCards[kNumStreets] = {0, 3, 4, 5};
constexpr auto kRelaxed = std::memory_order_relaxed;

void load_regrets(const DecisionNode* node, int bucket, int32_t* out) {
    const std::atomic<int32_t>* row = node->regret + static_cast<size_t>(bucket) * node->num_actions;
    for (int a = 0; a < node->num_actions; ++a) out[a] = row[a].load(kRelaxed);
}

}  // namespace

// One per thread: its random numbers, its memory, and the hand it is on.
struct BlueprintTrainer::Worker {
    Worker(uint64_t seed, uint64_t stream) : rng(seed, stream), average_rng(seed ^ 0xA5A5A5A5A5A5A5A5ull, stream) {}
    Rng rng;
    Rng average_rng;  // only for add_to_average
    Arena arena;
    std::vector<uint8_t> path;  // actions taken from the root to the current node
    Card hole[kMaxSeats][2] = {};
    uint64_t decisions = 0, hand_ends = 0, pruned = 0;
};

// What differs between the branches of one traversal: the board cards dealt
// along this branch and the buckets they give.
struct BlueprintTrainer::Branch {
    uint64_t used = 0;  // cards dealt, hole cards included
    Card board[5] = {};
    int8_t board_cards = 0;
    int16_t bucket[kMaxSeats];
    Branch() { std::fill(std::begin(bucket), std::end(bucket), int16_t{-1}); }
};

BlueprintTrainer::BlueprintTrainer(const GameConfig& game, const BetMenu& menu, const Bucketer& buckets,
                                   const MccfrConfig& config, uint64_t seed, int threads)
    : game_(game), menu_(menu), buckets_(buckets), config_(config), seed_(seed) {
    for (int i = 0; i < threads; ++i) workers_.push_back(std::make_unique<Worker>(seed, static_cast<uint64_t>(i)));
    root_ = static_cast<DecisionNode*>(make_node(HandState(game_), workers_[0]->arena));
    ++workers_[0]->decisions;
}

BlueprintTrainer::~BlueprintTrainer() = default;

uint64_t BlueprintTrainer::decisions_reached() const {
    uint64_t sum = 0;
    for (const auto& w : workers_) sum += w->decisions;
    return sum;
}
uint64_t BlueprintTrainer::hand_ends_reached() const {
    uint64_t sum = 0;
    for (const auto& w : workers_) sum += w->hand_ends;
    return sum;
}
uint64_t BlueprintTrainer::pruned_actions() const {
    uint64_t sum = 0;
    for (const auto& w : workers_) sum += w->pruned;
    return sum;
}
size_t BlueprintTrainer::bytes_allocated() const {
    size_t sum = 0;
    for (const auto& w : workers_) sum += w->arena.used();
    return sum;
}

Node* BlueprintTrainer::make_node(const HandState& state, Arena& arena) const {
    if (state.is_terminal()) {
        auto* node = new (arena.allocate(sizeof(TerminalNode))) TerminalNode;
        node->terminal = 1;
        node->street = static_cast<uint8_t>(state.street());
        node->showdown = state.is_showdown();
        node->folded = state.folded_mask();
        for (int i = 0; i < state.num_players(); ++i) node->committed[i] = state.committed(i);
        return node;
    }
    std::vector<Action> actions;
    menu_.actions(state, actions);
    const int n = static_cast<int>(actions.size());
    auto* node = new (arena.allocate(sizeof(DecisionNode) + sizeof(std::atomic<Node*>) * static_cast<size_t>(n - 1))) DecisionNode;
    node->player = static_cast<uint8_t>(state.player_to_act());
    node->street = static_cast<uint8_t>(state.street());
    node->num_actions = static_cast<uint8_t>(n);
    node->has_fold = actions[0].type == ActionType::Fold;
    node->committed = state.committed(state.player_to_act());
    for (int a = 0; a < n; ++a) {
        HandState next = state;
        next.apply(actions[static_cast<size_t>(a)]);
        if (next.is_terminal()) node->terminal_children |= static_cast<uint16_t>(1u << a);
    }
    // The arena's memory is zeroed, which is a valid all-zero table.
    const size_t entries = static_cast<size_t>(buckets_.num_buckets(state.street())) * static_cast<size_t>(n);
    node->regret = static_cast<std::atomic<int32_t>*>(arena.allocate(entries * sizeof(std::atomic<int32_t>)));
    if (state.street() <= config_.average_max_round) {
        node->average = static_cast<std::atomic<float>*>(arena.allocate(entries * sizeof(std::atomic<float>)));
    }
    return node;
}

// The node reached by `action`, created on first use. `worker.path` already
// ends with `action`; the betting is replayed from the start of the hand to
// find out what the new node looks like.
Node* BlueprintTrainer::get_child(Worker& worker, DecisionNode* node, int action) {
    Node* next = node->child[action].load(std::memory_order_acquire);
    if (next) return next;
    HandState state(game_);
    std::vector<Action> actions;
    for (const uint8_t step : worker.path) {
        menu_.actions(state, actions);
        state.apply(actions[step]);
    }
    Node* created = make_node(state, worker.arena);
    if (node->child[action].compare_exchange_strong(next, created, std::memory_order_acq_rel)) {
        ++(created->terminal ? worker.hand_ends : worker.decisions);
        return created;
    }
    return next;  // another thread got there first; its node is the one in the tree
}

// Chance is sampled one card at a time, each the k-th card not yet dealt.
static Card draw_card(Rng& rng, uint64_t& used) {
    int k = static_cast<int>(rng.below(static_cast<uint32_t>(kNumCards - std::popcount(used))));
    for (int card = 0;; ++card) {
        if (used >> card & 1) continue;
        if (k-- == 0) {
            used |= 1ull << card;
            return static_cast<Card>(card);
        }
    }
}

void BlueprintTrainer::deal_hole_cards(Worker& worker, Branch& branch) {
    for (int p = 0; p < game_.num_players; ++p) {
        worker.hole[p][0] = draw_card(worker.rng, branch.used);
        worker.hole[p][1] = draw_card(worker.rng, branch.used);
    }
}

void BlueprintTrainer::deal_board(Worker& worker, Branch& branch, int cards) {
    if (branch.board_cards >= cards) return;
    while (branch.board_cards < cards) branch.board[branch.board_cards++] = draw_card(worker.rng, branch.used);
    std::fill(std::begin(branch.bucket), std::end(branch.bucket), int16_t{-1});
}

int BlueprintTrainer::bucket_of(Worker& worker, Branch& branch, const DecisionNode* node) {
    int16_t& bucket = branch.bucket[node->player];
    if (bucket < 0) bucket = static_cast<int16_t>(buckets_.bucket(node->street, worker.hole[node->player], branch.board));
    return bucket;
}

// Adds `x` to a running total held as a 4-byte float. Once the total is large
// a small addition would be rounded away, so it is then added as a larger
// step with proportionally smaller probability, which keeps the total right
// on average. The random numbers come from their own stream so that turning
// averaging on does not change which hands are dealt.
static void add_to_average(std::atomic<float>& total, float x, Rng& rng) {
    const float now = total.load(kRelaxed);
    const float step = now * (1.0f / 65536);
    if (x >= step) {
        total.store(now + x, kRelaxed);
    } else if (rng.uniform() * step < x) {
        total.store(now + step, kRelaxed);
    }
}

// TRAVERSE-MCCFR and, with `prune` set, TRAVERSE-MCCFR-P.
double BlueprintTrainer::traverse(Worker& worker, Node* base, int player, bool prune, Branch branch) {
    if (base->terminal) {
        const auto* end = static_cast<const TerminalNode*>(base);
        if (end->folded >> player & 1) return -end->committed[player];
        uint32_t strength[kMaxSeats] = {};
        if (end->showdown) {
            // Players all-in before the river: the rest of the board is dealt now.
            deal_board(worker, branch, 5);
            for (int p = 0; p < game_.num_players; ++p) {
                if (end->folded >> p & 1) continue;
                const Card cards[7] = {worker.hole[p][0], worker.hole[p][1], branch.board[0], branch.board[1],
                                       branch.board[2], branch.board[3], branch.board[4]};
                strength[p] = evaluate(cards, 7);
            }
        }
        return settle(end->committed, end->folded, strength, game_.num_players, player);
    }

    auto* node = static_cast<DecisionNode*>(base);
    deal_board(worker, branch, kBoardCards[node->street]);  // the chance node before this round
    const int num_actions = node->num_actions;
    const int bucket = bucket_of(worker, branch, node);
    std::atomic<int32_t>* regret = node->regret + static_cast<size_t>(bucket) * static_cast<size_t>(num_actions);
    int32_t regrets[kMaxActions];
    load_regrets(node, bucket, regrets);
    double sigma[kMaxActions];
    regret_matching(regrets, num_actions, sigma);

    if (node->player != player) {
        if (config_.average_when_others_act && node->average) {
            std::atomic<float>* average = node->average + static_cast<size_t>(bucket) * static_cast<size_t>(num_actions);
            for (int a = 0; a < num_actions; ++a) {
                if (sigma[a] > 0) add_to_average(average[a], static_cast<float>(sigma[a]), worker.average_rng);
            }
        }
        const int a = sample_action(sigma, num_actions, worker.rng.uniform());
        worker.path.push_back(static_cast<uint8_t>(a));
        const double value = traverse(worker, get_child(worker, node, a), player, prune, branch);
        worker.path.pop_back();
        return value;
    }

    double value = 0;
    double action_value[kMaxActions];
    bool explored[kMaxActions];
    for (int a = 0; a < num_actions; ++a) {
        // Never pruned: the last betting round, and actions that end the hand.
        explored[a] = !prune || regrets[a] > config_.prune_threshold || node->street == kNumStreets - 1 ||
                      (node->terminal_children >> a & 1);
        if (!explored[a]) {
            ++worker.pruned;
            continue;
        }
        if (a == 0 && node->has_fold) {
            // Folding: the traverser loses what they have put in, whatever
            // the others go on to do.
            action_value[a] = -node->committed;
        } else {
            worker.path.push_back(static_cast<uint8_t>(a));
            action_value[a] = traverse(worker, get_child(worker, node, a), player, prune, branch);
            worker.path.pop_back();
        }
        value += sigma[a] * action_value[a];
    }
    for (int a = 0; a < num_actions; ++a) {
        if (!explored[a]) continue;
        // Regrets are 4-byte integers with a floor.
        const int64_t updated = regret[a].load(kRelaxed) + std::llround(action_value[a] - value);
        regret[a].store(static_cast<int32_t>(std::clamp<int64_t>(updated, config_.regret_floor,
                                                                 std::numeric_limits<int32_t>::max())),
                        kRelaxed);
    }
    return value;
}

// UPDATE-STRATEGY. `player` has not folded on the way here.
void BlueprintTrainer::update_strategy(Worker& worker, Node* base, int player, Branch branch) {
    if (base->terminal) {
        const auto* end = static_cast<const TerminalNode*>(base);
        // The reference trainer deals out the board before it sees that the
        // hand is over; doing the same keeps the two in step.
        if (end->showdown && !(end->folded >> player & 1)) deal_board(worker, branch, 5);
        return;
    }
    auto* node = static_cast<DecisionNode*>(base);
    deal_board(worker, branch, kBoardCards[node->street]);
    if (node->street > config_.average_max_round) return;  // average tracked on the first round only
    const int num_actions = node->num_actions;
    if (node->player == player) {
        const int bucket = bucket_of(worker, branch, node);
        int32_t regrets[kMaxActions];
        load_regrets(node, bucket, regrets);
        double sigma[kMaxActions];
        regret_matching(regrets, num_actions, sigma);
        const int a = sample_action(sigma, num_actions, worker.rng.uniform());
        std::atomic<float>& count = node->average[static_cast<size_t>(bucket) * static_cast<size_t>(num_actions) + static_cast<size_t>(a)];
        count.store(count.load(kRelaxed) + 1, kRelaxed);
        if (a == 0 && node->has_fold) return;
        worker.path.push_back(static_cast<uint8_t>(a));
        update_strategy(worker, get_child(worker, node, a), player, branch);
        worker.path.pop_back();
    } else {
        for (int a = 0; a < num_actions; ++a) {
            worker.path.push_back(static_cast<uint8_t>(a));
            update_strategy(worker, get_child(worker, node, a), player, branch);
            worker.path.pop_back();
        }
    }
}

// Lines 9 to 19 for one value of t.
void BlueprintTrainer::iteration(Worker& worker, int64_t t) {
    for (int player = 0; player < game_.num_players; ++player) {
        if (!config_.average_when_others_act && t % config_.strategy_interval == 0) {
            Branch branch;
            deal_hole_cards(worker, branch);
            update_strategy(worker, root_, player, branch);
        }
        const bool prune = t > config_.prune_after && worker.rng.uniform() >= config_.explore_probability;
        Branch branch;
        deal_hole_cards(worker, branch);
        traverse(worker, root_, player, prune, branch);
    }
}

void BlueprintTrainer::run(int64_t iterations) {
    const int64_t target = t_ + iterations;
    while (t_ < target) {
        // Run up to the next discount, which needs every thread stopped.
        int64_t stop = target;
        const bool discounting = config_.discount_interval > 0 && t_ < config_.discount_until;
        if (discounting) stop = std::min(stop, (t_ / config_.discount_interval + 1) * config_.discount_interval);

        std::atomic<int64_t> next{t_};
        auto work = [&](Worker& worker) {
            for (;;) {
                const int64_t t = next.fetch_add(1, kRelaxed) + 1;
                if (t > stop) return;
                iteration(worker, t);
            }
        };
        std::vector<std::thread> pool;
        for (size_t i = 1; i < workers_.size(); ++i) pool.emplace_back(work, std::ref(*workers_[i]));
        work(*workers_[0]);
        for (auto& thread : pool) thread.join();
        t_ = stop;

        // Lines 20 to 26.
        if (config_.discount_interval > 0 && t_ < config_.discount_until && t_ % config_.discount_interval == 0) {
            const double periods = static_cast<double>(t_ / config_.discount_interval);
            discount(periods / (periods + 1));
        }
    }
}

void BlueprintTrainer::discount(double d) {
    // Split the tree into subtrees a few levels down and share them out.
    std::vector<const DecisionNode*> top, subtrees;
    auto split = [&](auto&& self, const DecisionNode* node, int depth) -> void {
        if (depth == 4) return subtrees.push_back(node);
        top.push_back(node);
        for (int a = 0; a < node->num_actions; ++a) {
            const Node* next = child(node, a);
            if (next && !next->terminal) self(self, as_decision(next), depth + 1);
        }
    };
    split(split, root_, 0);
    auto scale = [&](const DecisionNode* node) {
        const size_t entries = static_cast<size_t>(buckets_.num_buckets(node->street)) * node->num_actions;
        for (size_t i = 0; i < entries; ++i) {
            node->regret[i].store(static_cast<int32_t>(std::lround(node->regret[i].load(kRelaxed) * d)), kRelaxed);
            if (node->average) node->average[i].store(static_cast<float>(node->average[i].load(kRelaxed) * d), kRelaxed);
        }
    };
    for (const DecisionNode* node : top) scale(node);
    std::atomic<size_t> next{0};
    auto work = [&] {
        for (size_t i; (i = next.fetch_add(1)) < subtrees.size();) walk(subtrees[i], scale);
    };
    std::vector<std::thread> pool;
    for (size_t i = 1; i < workers_.size(); ++i) pool.emplace_back(work);
    work();
    for (auto& thread : pool) thread.join();
}

void BlueprintTrainer::current_strategy(const DecisionNode* node, int bucket, double* sigma) const {
    int32_t regrets[kMaxActions];
    load_regrets(node, bucket, regrets);
    regret_matching(regrets, node->num_actions, sigma);
}

bool BlueprintTrainer::average_strategy(const DecisionNode* node, int bucket, double* sigma) const {
    if (!node->average) return false;
    const std::atomic<float>* row = node->average + static_cast<size_t>(bucket) * node->num_actions;
    double sum = 0;
    for (int a = 0; a < node->num_actions; ++a) sum += row[a].load(kRelaxed);
    if (sum <= 0) return false;
    for (int a = 0; a < node->num_actions; ++a) sigma[a] = row[a].load(kRelaxed) / sum;
    return true;
}

// ---- Saving and loading -----------------------------------------------------
//
// The file is the tree written depth first. Each child is one byte (0 never
// reached, 1 decision, 2 hand over) followed, for a decision, by its regrets,
// its average counts if it has them, and then its own children.

namespace {

constexpr char kMagic[8] = {'P', 'K', 'C', 'K', 'P', 'T', '0', '1'};

struct Header {
    char magic[8];
    uint64_t fingerprint;
    int64_t iterations;
    uint64_t resumes;
};

}  // namespace

static uint64_t setup_fingerprint(const GameConfig& game, const BetMenu& menu, const Bucketer& buckets, int average_max_round,
                                  bool average_when_others_act = false) {
    uint64_t hash = menu.fingerprint();
    const auto mix = [&](uint64_t value) { hash = (hash ^ value) * 1099511628211ull; };
    mix(static_cast<uint64_t>(game.num_players)), mix(static_cast<uint64_t>(game.starting_stack));
    mix(static_cast<uint64_t>(game.small_blind)), mix(static_cast<uint64_t>(game.big_blind));
    if (game.bomb_ante > 0) mix(0xB0B0ull), mix(static_cast<uint64_t>(game.bomb_ante));  // ordinary games keep their old fingerprint
    for (int round = 0; round < kNumStreets; ++round) mix(static_cast<uint64_t>(buckets.num_buckets(round)));
    mix(static_cast<uint64_t>(std::min(average_max_round, kNumStreets)));
    if (average_when_others_act) mix(0x7472756561766721ull);  // a different kind of average: not interchangeable
    return hash;
}

bool BlueprintTrainer::save(const std::string& path, std::string* error) const {
    const std::string temporary = path + ".tmp";
    std::FILE* file = std::fopen(temporary.c_str(), "wb");
    if (!file) {
        if (error) *error = "cannot write " + temporary;
        return false;
    }
    Header header{};
    std::memcpy(header.magic, kMagic, sizeof kMagic);
    header.fingerprint = setup_fingerprint(game_, menu_, buckets_, config_.average_max_round, config_.average_when_others_act);
    header.iterations = t_;
    header.resumes = resumes_;
    bool ok = std::fwrite(&header, sizeof header, 1, file) == 1;
    auto write = [&](auto&& self, const DecisionNode* node) -> void {
        const size_t entries = static_cast<size_t>(buckets_.num_buckets(node->street)) * node->num_actions;
        ok = ok && std::fwrite(node->regret, sizeof(int32_t), entries, file) == entries;
        if (node->average) ok = ok && std::fwrite(node->average, sizeof(float), entries, file) == entries;
        for (int a = 0; a < node->num_actions; ++a) {
            const Node* next = child(node, a);
            std::fputc(!next ? 0 : next->terminal ? 2 : 1, file);
            if (next && !next->terminal) self(self, as_decision(next));
        }
    };
    write(write, root_);
    ok = std::fclose(file) == 0 && ok;
    // The old file is replaced only once the new one is complete.
    ok = ok && std::rename(temporary.c_str(), path.c_str()) == 0;
    if (!ok && error) *error = "failed while writing " + path;
    return ok;
}

bool BlueprintTrainer::load(const std::string& path, std::string* error) {
    std::FILE* file = std::fopen(path.c_str(), "rb");
    const auto fail = [&](const std::string& message) {
        if (error) *error = message;
        if (file) std::fclose(file);
        return false;
    };
    if (!file) return fail("cannot read " + path);
    Header header{};
    if (std::fread(&header, sizeof header, 1, file) != 1 || std::memcmp(header.magic, kMagic, sizeof kMagic) != 0) {
        return fail(path + " is not a checkpoint");
    }
    if (header.fingerprint != setup_fingerprint(game_, menu_, buckets_, config_.average_max_round, config_.average_when_others_act)) {
        return fail(path + " was trained with a different game, bet menu or bucket count");
    }
    if (decisions_reached() != 1) return fail("a checkpoint can only be loaded into a new trainer");

    Worker& worker = *workers_[0];
    bool ok = true;
    std::vector<Action> actions;
    auto read = [&](auto&& self, DecisionNode* node, const HandState& state) -> void {
        const size_t entries = static_cast<size_t>(buckets_.num_buckets(node->street)) * node->num_actions;
        ok = ok && std::fread(node->regret, sizeof(int32_t), entries, file) == entries;
        if (node->average) ok = ok && std::fread(node->average, sizeof(float), entries, file) == entries;
        for (int a = 0; ok && a < node->num_actions; ++a) {
            const int kind = std::fgetc(file);
            if (kind == 0) continue;
            menu_.actions(state, actions);
            HandState next = state;
            next.apply(actions[static_cast<size_t>(a)]);
            Node* created = make_node(next, worker.arena);
            if (kind == EOF || (kind == 2) != static_cast<bool>(created->terminal)) {
                ok = false;
                return;
            }
            node->child[a].store(created, std::memory_order_release);
            ++(created->terminal ? worker.hand_ends : worker.decisions);
            if (!created->terminal) self(self, static_cast<DecisionNode*>(created), next);
        }
    };
    read(read, root_, HandState(game_));
    if (!ok) return fail(path + " is truncated or damaged");
    std::fclose(file);
    t_ = header.iterations;
    // A resumed run must not replay the random numbers of the run it continues.
    resumes_ = header.resumes + 1;
    for (size_t i = 0; i < workers_.size(); ++i) workers_[i]->rng = Rng(seed_, i + 1000003 * resumes_);
    return true;
}

}  // namespace poker
