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
// tree updates all hands at once. Showdowns are evaluated for all hands
// together in one sweep over the hands sorted by strength.
//
// tests/reference_subgame.cpp is the same algorithm written plainly. This
// version does the same arithmetic faster: only the hands that are possible,
// packed in arrays; memory taken once; threads that stay alive. The two must
// agree (tests/test_search.cpp).

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "abstraction/bet_menu.h"
#include "core/card.h"
#include "game/hand_state.h"
#include "search/thread_pool.h"

namespace poker {

inline constexpr int kNumHoleCardPairs = 1326;

// Hole-card pairs are numbered 0..1325 in a fixed order.
int hole_pair_index(Card a, Card b);
const std::array<std::array<Card, 2>, kNumHoleCardPairs>& hole_pairs();

// How likely each hand is, up to scale. Hands that share a card with the
// board must be zero.
using Range = std::array<float, kNumHoleCardPairs>;

class Subgame {
public:
    // `root` is a hand with two players left in, at a decision on the turn
    // or the river (others may have folded earlier; their chips stay in the
    // pot). `board` is its four or five board cards, `menu` the bet sizes to
    // consider from here on, and `reach[k]` the range of the k-th of the two
    // players in seat order. player() answers with the same k; seat(k) is
    // that player's seat in the hand.
    //
    // `path` is what has actually been done since `root`. Those actions are
    // put in the tree even when the menu does not offer them, so that an
    // opponent's real bet is answered as part of a solved game and not as a
    // guess about which hands make it. Each is also assumed to be made a
    // small share of the time with every hand (kTremble), so the answer to
    // a bet the solution would never make is still worked out.
    //
    // With `later_average` false, a subgame from the turn keeps no average
    // strategy for its river decisions. Play never reads it (the river is
    // solved again when its card comes) and it is half the memory the solver
    // goes through; only exploitability() needs it.
    Subgame(const HandState& root, const Card* board, int board_cards, const BetMenu& menu, const Range reach[2], int threads = 1,
            const std::vector<Action>& path = {}, bool later_average = true);

    static constexpr float kTremble = 0.1f;
    // A different share, for measuring what that assumption does. Call before solve().
    void set_tremble(float share) { tremble_ = share; }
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
    // Time spent so far in each stage of a pass from the turn: collecting,
    // the rivers, averaging over the rivers, combining.
    const std::array<double, 4>& stage_seconds() const { return stage_seconds_; }

    // The tree, for reading strategies. Node 0 is the root.
    int num_nodes() const { return static_cast<int>(nodes_.size()); }
    int num_decisions() const { return decisions_; }
    const std::vector<Action>& actions(int node) const { return nodes_[static_cast<size_t>(node)].actions; }
    int player(int node) const { return nodes_[static_cast<size_t>(node)].player; }
    int seat(int k) const { return seat_[k]; }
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

    // The hands that are possible in one situation, packed together so the
    // inner loops run over plain arrays. `Level` 0 is the subgame's first
    // betting round; when that is the turn, there is one further level for
    // each river card. On a level where all five board cards are known the
    // hands are kept in order of strength.
    struct Level {
        int size = 0;
        std::vector<uint16_t> pair;      // which hole-card pair each packed hand is
        std::vector<uint8_t> card0, card1;
        std::vector<float> strength;     // only where the board is complete
        std::vector<uint16_t> parent;    // a river level: where each hand sits in level 0
    };
    // Working memory for one thread, handed out and given back in stack order.
    struct Scratch {
        std::vector<float> memory;
        size_t top = 0;
        float* take(size_t n) {
            float* out = memory.data() + top;
            top += n;
            return out;
        }
    };

    int build(const HandState& state, bool river_known, size_t depth);
    const Level& level_of(const Node& node, int world) const { return levels_[node.river && root_street_ == 2 ? static_cast<size_t>(world) + 1 : 0]; }
    size_t slot(const Node& node, int world) const;

    void traverse(Scratch& scratch, int node, int world, int traverser, const float* opponent_reach, const float* own_reach,
                  float* values, bool best_response, bool update);
    void showdown(const Level& level, float amount, const float* opponent_reach, float* values) const;
    void fold(const Level& level, float amount, const float* opponent_reach, float* values) const;
    // sigma[action * hands + hand]: regret matching, or the average strategy.
    void node_strategy(const Node& node, int world, float* sigma, bool average, bool trembling) const;
    void pass(int traverser, float* values, bool best_response, bool update);
    double root_value(int player, bool best_response);
    float tremble_ = kTremble;
    // Where a pass from the turn has got to (see pass()). A river subgame is
    // always in Rivers.
    enum class Stage { Collect, Rivers, Combine };
    Stage stage_ = Stage::Rivers;
    std::vector<int> pending_;           // the places the river card comes, in the order walked
    std::vector<float> pending_reach_;   // for each: the opponent's range, then the traverser's
    std::vector<float> pending_values_;  // for each: the traverser's values, once worked out
    std::vector<float> results_;         // for each place and river card: the values on that river
    size_t cursor_ = 0;
    std::array<double, 4> stage_seconds_{};
    // A per-thread buffer for node_strategy's running totals.
    static std::vector<float>& totals() {
        static thread_local std::vector<float> buffer;
        return buffer;
    }

    const BetMenu* menu_ = nullptr;
    std::vector<Action> path_;
    bool later_average_ = true;
    int path_node_ = 0;
    std::vector<Node> nodes_;
    int decisions_ = 0;
    int root_street_ = 3;
    int iterations_ = 0;
    float root_pot_ = 1;
    int seat_[2] = {0, 1};
    float dead_half_ = 0;
    std::array<Card, 5> board_{};
    uint64_t board_mask_ = 0;
    std::vector<Level> levels_;
    std::vector<int> river_cards_;       // the cards that can come, when the subgame starts on the turn
    size_t world_stride_ = 0;            // hands in the largest river level
    std::vector<float> reach_[2];        // the two ranges, packed for level 0
    // regret_[slot + action * hands + hand], and the same for average_.
    std::vector<float> regret_, average_;
    std::unique_ptr<ThreadPool> pool_;
    std::vector<Scratch> scratch_;
};

}  // namespace poker
