#pragma once

// Search to the end of the hand for any number of players, carrying every
// player's whole range through the tree.
//
// The sampled solver (multi_subgame.h) deals one hand to each player on every
// pass, so what it learns about a decision is as noisy as one deal. This one
// is the paper's other solver, "vector-based Linear CFR that samples one set
// of public board cards per thread": at every node it holds, for each player,
// how likely each of the 1,326 hands is to have got there, and works out the
// value of every hand of the player being updated against all of the others'
// hands at once. Only the board cards still to come are sampled. A pass costs
// far more than a sampled one and is worth far more.
//
// It has no depth limit: it is for subgames small enough to walk whole, which
// is the turn and the river with any number of players and the flop with two.
// On the first betting round every hand is its own; on later rounds hands
// share the blueprint's buckets.
//
// With two players the values are exact, including the hands the two cannot
// both hold. With more, each opponent's hands are weighed against the hand
// being valued but not against each other's: two opponents are allowed to
// hold the same card. The error is a few percent of the weights, the same
// for every action.

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <vector>

#include "abstraction/bet_menu.h"
#include "abstraction/bucketer.h"
#include "core/card.h"
#include "core/rng.h"
#include "game/hand_state.h"
#include "search/solution.h"
#include "search/subgame.h"
#include "search/subgame_buckets.h"

namespace poker {

class VectorSubgame : public SearchSolution {
public:
    // `root` is the hand at the start of a betting round and `board` the
    // cards on it. `ranges` has one entry per seat.
    VectorSubgame(const HandState& root, const Card* board, int board_cards, const BetMenu& menu, const Bucketer& buckets,
                  const std::vector<Range>& ranges, const std::vector<Action>& path, const SearchOptions& options,
                  const SubgameBuckets* own_buckets = nullptr);

    void solve(int64_t passes) override;  // one pass: a board, and every player updated once
    void solve_for(double seconds, int64_t min_passes = 20) override;
    int64_t passes() const override { return passes_.load(); }

    int num_decisions() const override { return decisions_; }
    int num_leaves() const override { return 0; }
    size_t memory_bytes() const override { return (regret_.size() + average_.size()) * sizeof(float); }

    int path_node() const override { return path_node_; }
    int action_index(int node, Action action) const override;
    const std::vector<Action>& actions(int node) const override { return nodes_[static_cast<size_t>(node)].actions; }
    int player(int node) const override { return nodes_[static_cast<size_t>(node)].player; }
    int child_decision(int node, int action) const override;
    void current_strategy(int node, int pair, double* sigma) const override;
    void average_strategy(int node, std::vector<float>& probability) const override;

    // What each seat expects to win under the strategies of the last pass,
    // summed over the hands it can hold and the hands the others can, on one
    // sampled board. A check on the arithmetic: with ranges that share no
    // cards the seats' values sum to nothing.
    std::vector<double> root_values(uint64_t seed);

private:
    enum class Kind : uint8_t { Decision, Won, Showdown };
    struct Node {
        Kind kind = Kind::Decision;
        uint8_t player = 0;
        uint8_t street = 0;
        int16_t frozen = -1;
        int forced = -1;
        int payload = -1;      // a terminal's index
        int infos = 0;         // hands or buckets told apart here
        int committed = 0;     // what the acting player has put in: what folding loses
        size_t offset = 0;
        std::vector<Action> actions;
        std::vector<int> children;
    };
    struct Terminal {
        std::array<int, kMaxSeats> committed{};
        uint32_t folded = 0;
        int pot = 0;
    };
    struct Worker {
        Rng rng;
        std::array<Card, 5> board{};
        std::vector<uint8_t> blocked;                 // per hand: holds a board card
        std::vector<uint32_t> strength;               // per hand, with the whole board
        std::vector<uint16_t> order;                  // the possible hands, weakest first
        std::vector<int16_t> bucket[kNumStreets];     // per hand, on the rounds after the first
        std::vector<float> reach;                     // the root ranges without the blocked hands, seat after seat
        std::vector<float> memory;                    // working arrays, handed out in stack order
        size_t top = 0;
        // The working memory is never grown: arrays already handed out must stay where they are.
        Worker(uint64_t seed, uint64_t stream, size_t floats) : rng(seed, stream), memory(floats) {}
        float* take(size_t n) {
            if (top + n > memory.size()) std::abort();
            float* out = memory.data() + top;
            top += n;
            return out;
        }
    };

    int build(const HandState& state, size_t depth, int level);
    void deal(Worker& worker) const;
    // Fills values[hand] for `traverser` below `node`. reach[seat] is how
    // likely each of that seat's hands is to have come this far.
    void walk(Worker& worker, int node, int traverser, const float* const* reach, float* values, float weight);
    void node_sigma(const Worker& worker, const Node& node, float* sigma) const;
    // For each hand: the weight of the hands of one other player that share no card with it.
    void compatible(const Worker& worker, const float* reach, float* out) const;
    void others(Worker& worker, int traverser, const float* const* reach, uint32_t seats, float* out) const;
    void showdown(Worker& worker, const Terminal& end, int traverser, const float* const* reach, float* values) const;
    void run(Worker& worker, int64_t until, double seconds);

    const BetMenu& menu_;
    const Bucketer& buckets_;
    const SubgameBuckets* own_buckets_ = nullptr;  // for the later rounds; the blueprint's when null
    SearchOptions options_;
    std::vector<Action> path_;
    int root_street_ = 0;
    int num_seats_ = 0;
    std::vector<int> seats_;                  // the players still in at the root
    std::array<Card, 5> board_{};
    int board_cards_ = 0;
    uint64_t board_mask_ = 0;
    std::vector<float> ranges_;               // per seat still in: 1,326 weights
    std::vector<Node> nodes_;
    std::vector<Terminal> terminals_;
    std::vector<std::vector<float>> frozen_;
    int decisions_ = 0;
    int path_node_ = -1;
    int depth_ = 0;       // the longest line of play in the tree
    size_t most_actions_ = 2;
    std::vector<float> regret_, average_;
    std::atomic<int64_t> passes_{0};
    size_t working_floats() const { return (static_cast<size_t>(depth_) + 4) * (2 * most_actions_ + 12) * kNumHoleCardPairs; }
};

}  // namespace poker
