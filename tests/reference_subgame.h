#pragma once

// Solves the rest of a hand with two players left from the start of the turn or the river.
//
// This is the "unsafe" re-solving Pluribus uses: take the
// probability that each player holds each hand as given, and solve the game
// from here to the end with those as the starting ranges. Unlike the
// blueprint there are no card buckets (every hand is its own) and the pot and
// stacks are the real ones.
//
// The solver is CFR+ in vector form: at every betting node it carries one
// number per hand instead of sampling a deal, so one pass over the betting
// tree updates all 1,326 hands at once. Showdowns are evaluated for all hands
// together in one sweep over the hands sorted by strength.

#include <array>
#include <cstdint>
#include <vector>

#include "abstraction/bet_menu.h"
#include "core/card.h"
#include "game/hand_state.h"
#include "search/subgame.h"

namespace poker {

// The solver as first written: simple, slow and checked against a known
// solution. The fast solver in src/search/subgame.cpp must give the same
// strategies; tests/test_search.cpp compares them.
class ReferenceSubgame {
public:
    // `root` is a two-player hand at a decision on the turn or the river,
    // `board` its four or five board cards, `menu` the bet sizes to consider
    // from here on, and `reach[p]` the range of the player in position p.
    //
    // `path` is what has actually been done since `root`. Those actions are
    // put in the tree even when the menu does not offer them, so that an
    // opponent's real bet is answered as part of a solved game and not as a
    // guess about which hands make it. Each is also assumed to be made a
    // small share of the time with every hand (kTremble), so the answer to
    // a bet the solution would never make is still worked out.
    ReferenceSubgame(const HandState& root, const Card* board, int board_cards, const BetMenu& menu, const Range reach[2], int threads = 1,
            const std::vector<Action>& path = {});

    static constexpr float kTremble = 0.1f;
    // The node the path leads to (the root when there is no path), or -1
    // if it leaves the first betting round or ends the hand.
    int path_node() const { return path_node_; }
    // Which of a node's actions `action` is, or -1.
    int action_index(int node, Action action) const;

    // Runs more iterations of CFR+ (each updates both players once).
    void solve(int iterations);
    // Runs until `seconds` have passed, and at least `min_iterations`.
    void solve_for(double seconds, int min_iterations = 20);
    int iterations() const { return iterations_; }

    // The tree, for reading strategies. Node 0 is the root.
    int num_nodes() const { return static_cast<int>(nodes_.size()); }
    int num_decisions() const { return decisions_; }
    const std::vector<Action>& actions(int node) const { return nodes_[static_cast<size_t>(node)].actions; }
    int player(int node) const { return nodes_[static_cast<size_t>(node)].player; }
    // The node an action leads to, or -1 if the hand ends or moves past this
    // subgame's first betting round.
    int child_decision(int node, int action) const;

    // The average strategy at a node of the subgame's first betting round:
    // probability[hand * actions + action]. Hands outside the range get a
    // uniform row. At a node on the path it includes the small share of the
    // real action every hand is assumed to take.
    void strategy(int node, std::vector<float>& probability) const;

    // How much a best-responding opponent gains over the solved strategies,
    // averaged over the two players, as a fraction of the pot at the root.
    // Zero at an exact solution.
    double exploitability() const;

    size_t memory_bytes() const { return (regret_.size() + average_.size()) * sizeof(float); }

private:
    enum class Kind : uint8_t { Decision, Fold, Showdown, Chance };
    struct Node {
        Kind kind = Kind::Decision;
        uint8_t player = 0;          // who acts; for a fold, who folded
        uint8_t river = 0;           // true when the river card is already known here
        float amount = 0;            // chips the winner gains at a terminal node
        std::vector<Action> actions;
        std::vector<int> children;
        int forced = -1;             // the action really taken here, when the node is on the path
        size_t offset = 0;           // of this node's numbers in regret_ and average_
    };

    int build(const HandState& state, bool river_known, size_t depth);
    const float* strength_of(int world) const { return &strength_[static_cast<size_t>(world) * kNumHoleCardPairs]; }
    size_t slot(const Node& node, int world) const;

    void traverse(int node, int world, int traverser, const float* opponent_reach, const float* own_reach, float* values,
                  bool best_response, bool update);
    void showdown(int world, float amount, const float* opponent_reach, float* values) const;
    void fold(const Node& node, int traverser, const float* opponent_reach, float* values) const;
    void current_strategy(const Node& node, int world, std::vector<float>& sigma, bool average) const;
    void tremble(const Node& node, std::vector<float>& sigma) const;
    double root_value(int player, bool best_response);

    const BetMenu* menu_ = nullptr;
    std::vector<Action> path_;
    int path_node_ = 0;
    std::vector<Node> nodes_;
    int decisions_ = 0;
    int root_street_ = 3;
    int threads_ = 1;
    int iterations_ = 0;
    float root_pot_ = 1;
    std::array<Card, 5> board_{};
    uint64_t board_mask_ = 0;
    Range reach_[2];
    std::vector<float> regret_, average_;
    // For each river card (or the one real river): hand strength, and the
    // hands in increasing order of strength. Zero strength = not possible.
    std::vector<float> strength_;
    std::vector<std::vector<uint16_t>> order_;
};

}  // namespace poker
