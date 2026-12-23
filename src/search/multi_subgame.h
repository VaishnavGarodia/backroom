#pragma once

// Search for a hand with any number of players, after the Pluribus paper
// (supplement, "Further details of the real-time search algorithm";
// docs/settings.md).
//
// The subgame starts at the beginning of the current betting round, with a
// range of hands for every player still in. On that round every hand is its
// own; on later rounds hands share the blueprint's buckets. The pot and the
// stacks are the real ones and the bet sizes come from a search menu, with
// whatever has really been done on the round put into the tree.
//
// How far it runs is the caller's choice (the paper's rule is applied in
// search_hand.cpp): to the end of the hand, or to a depth limit. At the depth
// limit each player still in picks, hand by hand, one of four ways to play
// the rest of the hand: the blueprint as it is, or the blueprint leaning five
// times harder towards folding, calling or raising. The pick is solved like
// any other action, and its value is found by playing the hand out.
//
// The solver is Monte Carlo CFR with external sampling and linear weighting,
// as for the blueprint: each pass deals every player a hand from its range,
// deals the rest of the board, and walks the tree for one player, trying all
// of that player's actions and sampling everyone else's.

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <vector>

#include "abstraction/bet_menu.h"
#include "core/card.h"
#include "core/rng.h"
#include "game/hand_state.h"
#include "player/player.h"
#include "search/solution.h"
#include "search/subgame_buckets.h"
#include "search/subgame.h"

namespace poker {

// One sampled deal: a hand for each player still in and a whole board.
struct SampledDeal {
    std::array<std::array<Card, 2>, kMaxSeats> hole{};
    std::array<Card, 5> board{};
    std::array<uint16_t, kMaxSeats> pair{};                         // hole_pair_index of each hand
    std::array<uint32_t, kMaxSeats> strength{};                     // with the whole board
    std::array<std::array<int16_t, kNumStreets>, kMaxSeats> bucket{};  // the blueprint's bucket on each round
    std::array<std::array<int16_t, kNumStreets>, kMaxSeats> info{};    // the search's own bucket on each later round
};

inline constexpr int kContinuations = 4;  // blueprint; leaning to fold, to call, to raise

// Plays the rest of a hand out from a point in the blueprint, each player on
// its chosen continuation strategy.
class BlueprintRollout {
public:
    explicit BlueprintRollout(const BlueprintPlayer& player) : player_(player) {}

    // A point of the search tree, placed in the blueprint.
    struct Leaf {
        HandState abstract;                       // the blueprint's own view of the hand here
        int decision = -1;                        // where that is in the strategy file; -1 when it has no such place
        double scale = 1;                         // real pot over the blueprint's pot
        std::array<int, kMaxSeats> committed{};   // the real chips in, by seat
        uint32_t folded = 0;
        int players = 0;
        std::array<int, kMaxSeats> real_to_abstract{}, abstract_to_real{};
        explicit Leaf(const HandState& state) : abstract(state) {
            for (int i = 0; i < kMaxSeats; ++i) real_to_abstract[i] = abstract_to_real[i] = i;
        }
    };

    // What `seat` wins or loses over the whole hand, in real chips, when the
    // hand is played out from `leaf` with these cards and each seat on
    // `choice[seat]`. `scratch` is working memory that is overwritten.
    // With `stop`, the hand is given up as soon as that turns true (looked
    // at before every read of the blueprint, which can wait on the disk);
    // what is returned then means nothing and must not be used.
    double value(const Leaf& leaf, const SampledDeal& deal, const uint8_t* choice, int seat, Rng& rng, HandState& scratch,
                 std::vector<Action>& actions, const std::atomic<bool>* stop = nullptr) const;

    // The blueprint's probabilities leaning towards one kind of action:
    // multiplied by five and made to sum to one again.
    static void lean(double* sigma, const std::vector<Action>& actions, int choice);

    const BlueprintPlayer& player() const { return player_; }

private:
    const BlueprintPlayer& player_;
};

class MultiSubgame : public SearchSolution {
public:
    using Frozen = FrozenDecision;
    using Options = SearchOptions;

    // `root` is the hand at the start of a betting round and `board` the
    // cards on it. `ranges` has one entry per seat. `at_root` is the same
    // point in the blueprint, needed only when there is a depth limit.
    // `own_buckets` tells hands apart on the later rounds; without it the
    // blueprint's buckets do.
    MultiSubgame(const HandState& root, const Card* board, int board_cards, const BetMenu& menu, const BlueprintPlayer& blueprint,
                 const std::vector<Range>& ranges, const std::vector<Action>& path, const Options& options,
                 const BlueprintPlayer::Hand* at_root = nullptr, const SubgameBuckets* own_buckets = nullptr);

    void solve(int64_t passes) override;  // one pass is one walk of the tree for every player
    void solve_for(double seconds, int64_t min_passes = 100) override;
    int64_t passes() const override { return passes_.load(); }

    int num_nodes() const { return static_cast<int>(nodes_.size()); }
    int num_decisions() const override { return decisions_; }
    int num_leaves() const override { return static_cast<int>(leaves_.size()); }
    size_t memory_bytes() const override { return (regret_.size() + average_.size()) * sizeof(float); }

    int path_node() const override { return path_node_; }
    int action_index(int node, Action action) const override;
    const std::vector<Action>& actions(int node) const override { return nodes_[static_cast<size_t>(node)].actions; }
    int player(int node) const override { return nodes_[static_cast<size_t>(node)].player; }
    int child_decision(int node, int action) const override;
    void current_strategy(int node, int pair, double* sigma) const override;
    void average_strategy(int node, std::vector<float>& probability) const override;

private:
    enum class Kind : uint8_t { Decision, Won, Showdown, Leaf };
    struct Node {
        Kind kind = Kind::Decision;
        uint8_t player = 0;
        uint8_t street = 0;
        int16_t frozen = -1;      // index into frozen_, when the hero's real hand is held to what it played
        int forced = -1;          // the action really taken, on the path
        int payload = -1;         // a terminal's or a leaf's index in its own list
        int infos = 0;            // hands or buckets told apart here
        int committed = 0;        // what the acting player has put in: what folding loses
        size_t offset = 0;        // of this node's numbers in regret_ and average_
        std::vector<Action> actions;
        std::vector<int> children;
    };
    struct Terminal {
        std::array<int, kMaxSeats> committed{};
        uint32_t folded = 0;
    };
    struct LeafNode {
        BlueprintRollout::Leaf where;
        std::vector<int> seats;  // the players still in
        size_t offset = 0;       // of the continuation choices: seats * hands * kContinuations
        explicit LeafNode(const HandState& state) : where(state) {}
    };
    struct Worker {
        Rng rng;
        SampledDeal deal;
        HandState scratch;
        std::vector<Action> actions;
        // For a solve that runs to a time: when it is up, and whether the pass in hand was dropped for it.
        bool timed = false, dropped = false;
        int64_t until = 0;
        std::chrono::steady_clock::time_point deadline{};
        Worker(uint64_t seed, uint64_t stream, const HandState& state) : rng(seed, stream), scratch(state) {}
    };

    int build(const HandState& state, size_t depth, const BlueprintPlayer::Hand* blueprint, bool raised);
    int add_leaf(const HandState& state, const BlueprintPlayer::Hand* blueprint);
    bool deal(Worker& worker, int traverser) const;
    double traverse(Worker& worker, int node, int traverser, float weight, double own_reach, bool others_average = true);
    void pass_from_the_decision(Worker& worker, int traverser, float weight);
    double leaf_value(Worker& worker, const Node& node, int traverser, float weight, double own_reach, bool others_average);
    void node_sigma(const Node& node, int info, bool hero_hand, double* sigma) const;
    void run(Worker& worker, int64_t until, double seconds);

    const BetMenu& menu_;
    BlueprintRollout rollout_;
    const SubgameBuckets* own_buckets_ = nullptr;
    Options options_;
    std::vector<Action> path_;
    int root_street_ = 0;
    int num_seats_ = 0;
    std::vector<int> seats_;               // the players still in at the root
    std::array<Card, 5> board_{};
    int board_cards_ = 0;
    uint64_t board_mask_ = 0;
    std::vector<std::vector<float>> cumulative_;  // per seat: running total of its range, for sampling
    std::vector<Node> nodes_;
    std::vector<Terminal> terminals_;
    std::vector<LeafNode> leaves_;
    std::vector<std::vector<float>> frozen_;      // per frozen decision: probability by action of the node
    int decisions_ = 0;
    int path_node_ = -1;
    std::vector<int16_t> kind_;                   // before the flop: which of the 169 kinds each hand is
    int first_info(int pair) const { return kind_.empty() ? pair : kind_[static_cast<size_t>(pair)]; }
    std::vector<int> path_chain_;                 // the decisions on the path, from the root to just before path_node_
    std::vector<float> regret_, average_;
    std::atomic<int64_t> passes_{0};
    // A solve that runs to a time: true once the time is up and the least
    // number of passes has been made. A pass in hand is then dropped at its
    // next read of the blueprint.
    std::atomic<bool> time_up_{false};
    HandState root_;
};

}  // namespace poker
