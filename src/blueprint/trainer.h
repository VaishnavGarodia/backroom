#pragma once

// The full-scale blueprint trainer: Algorithm 1 of the supplement on
// no-limit hold'em with a bet menu and card buckets, with many threads
// updating one shared table.
//
// It makes the same decisions, in the same order, as the reference trainer
// in src/cfr/mccfr.h; with one thread the two produce identical regrets
// (tests/test_blueprint.cpp). What differs is the storage: regrets live in
// the betting tree, which is built as sequences are first reached.

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "abstraction/bet_menu.h"
#include "abstraction/bucketer.h"
#include "blueprint/tree.h"
#include "cfr/mccfr.h"
#include "core/rng.h"

namespace poker {

class BlueprintTrainer {
public:
    // `menu` and `buckets` must outlive the trainer.
    BlueprintTrainer(const GameConfig& game, const BetMenu& menu, const Bucketer& buckets, const MccfrConfig& config,
                     uint64_t seed, int threads);
    ~BlueprintTrainer();

    // Runs `iterations` more iterations (MCCFR-P, lines 8 to 26). One
    // iteration traverses once for every player.
    void run(int64_t iterations);

    int64_t iterations() const { return t_; }
    int num_players() const { return game_.num_players; }
    const GameConfig& game() const { return game_; }
    const BetMenu& menu() const { return menu_; }
    const Bucketer& buckets() const { return buckets_; }

    // Progress.
    uint64_t decisions_reached() const;
    uint64_t hand_ends_reached() const;
    uint64_t pruned_actions() const;
    size_t bytes_allocated() const;

    // Reading the tree. A child that was never reached is null.
    const DecisionNode* root() const { return root_; }
    static const Node* child(const DecisionNode* node, int action) { return node->child[action].load(std::memory_order_acquire); }
    static const DecisionNode* as_decision(const Node* node) { return static_cast<const DecisionNode*>(node); }

    // The current strategy at a decision, from regret matching.
    void current_strategy(const DecisionNode* node, int bucket, double* sigma) const;
    // The average strategy (first betting round only). False when nothing
    // has been counted there, in which case sigma is left untouched.
    bool average_strategy(const DecisionNode* node, int bucket, double* sigma) const;

    // Saves everything needed to continue training, and reads it back. The
    // game, menu and bucket counts must match the ones saved.
    bool save(const std::string& path, std::string* error) const;
    bool load(const std::string& path, std::string* error);

    // Calls fn(node) for every decision reached so far. Not for use while
    // run() is in progress.
    template <class Fn>
    void for_each_decision(Fn&& fn) const {
        walk(root_, fn);
    }

private:
    struct Worker;
    struct Branch;

    template <class Fn>
    static void walk(const DecisionNode* node, Fn& fn) {
        fn(node);
        for (int a = 0; a < node->num_actions; ++a) {
            const Node* next = child(node, a);
            if (next && !next->terminal) walk(as_decision(next), fn);
        }
    }

    Node* make_node(const HandState& state, Arena& arena) const;
    Node* get_child(Worker& worker, DecisionNode* node, int action);
    void deal_hole_cards(Worker& worker, Branch& branch);
    void deal_board(Worker& worker, Branch& branch, int cards);
    int bucket_of(Worker& worker, Branch& branch, const DecisionNode* node);
    double traverse(Worker& worker, Node* node, int player, bool prune, Branch branch);
    void update_strategy(Worker& worker, Node* node, int player, Branch branch);
    void iteration(Worker& worker, int64_t t);
    void discount(double d);

    GameConfig game_;
    const BetMenu& menu_;
    const Bucketer& buckets_;
    MccfrConfig config_;
    uint64_t seed_;
    int64_t t_ = 0;
    uint64_t resumes_ = 0;
    DecisionNode* root_ = nullptr;
    std::vector<std::unique_ptr<Worker>> workers_;
};

}  // namespace poker
