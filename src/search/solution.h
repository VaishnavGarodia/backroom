#pragma once

// What a solved subgame offers the hand that asked for it, whichever solver
// produced it (multi_subgame.h, vector_subgame.h).

#include <cstdint>
#include <vector>

#include "game/hand_state.h"

namespace poker {

// A decision the searching player has already made on this round: with the
// hand it really holds it keeps the probabilities it played it with, however
// often the round is solved again (the paper's rule).
struct FrozenDecision {
    size_t depth = 0;                              // how many actions into the round the decision was
    std::vector<std::pair<Action, float>> played;  // the probabilities the action was drawn from
};

struct SearchOptions {
    int threads = 1;
    // Depth limits, for the solver that has them. Neither is applied along
    // the path really taken.
    bool leaf_at_round_end = false;  // stop where the next betting round would begin
    int leaf_after_raises = 0;       // above zero: stop right after this many raises on the round
    // Stop at once on every line that leaves the path really taken before
    // the decision in hand: what would have followed is valued by the
    // blueprint's continuation, as at any other depth limit. The subgame
    // still starts at the beginning of the round, so the actions really
    // taken are solved and not assumed, but it stays small however many
    // players acted before the decision.
    bool leaf_off_path = false;
    // The player the search is for and the hand it really holds.
    int hero = -1;
    int hero_pair = -1;
    // The sampled solver deals this share of the hero's passes its real hand,
    // so the decisions that matter are visited far more often than a deal
    // from the range would.
    double hero_focus = 0.5;
    // The sampled solver starts this share of its passes at the decision in
    // hand instead of at the start of the round: the actions really taken
    // are followed, and what is learned below them is weighted by how likely
    // the other players' sampled hands were to take them. Without it a
    // decision that follows an action the solution makes rarely (a shove,
    // say) is hardly ever visited, and its strategy stays wherever the first
    // noisy passes left it.
    double path_focus = 0.5;
    std::vector<FrozenDecision> frozen;
    // Each hand of a range is kept at least this likely, relative to the
    // likeliest, so that the answer to an unexpected action exists.
    float range_floor = 0.002f;
    uint64_t seed = 1;
};

class SearchSolution {
public:
    virtual ~SearchSolution() = default;

    virtual void solve(int64_t passes) = 0;
    virtual void solve_for(double seconds, int64_t min_passes = 20) = 0;
    virtual int64_t passes() const = 0;

    virtual int num_decisions() const = 0;
    virtual int num_leaves() const = 0;
    virtual size_t memory_bytes() const = 0;

    // The node the path leads to, or -1 when it has left the first betting round or ended the hand.
    virtual int path_node() const = 0;
    virtual int action_index(int node, Action action) const = 0;
    virtual const std::vector<Action>& actions(int node) const = 0;
    virtual int player(int node) const = 0;
    // The decision an action leads to on the same betting round, or -1.
    virtual int child_decision(int node, int action) const = 0;

    // What one hand does at a node of the first betting round on the last
    // pass: the strategy the paper plays from.
    virtual void current_strategy(int node, int pair, double* sigma) const = 0;
    // The weighted average over all passes, for every hand:
    // probability[hand * actions + action]. A hand never reached gets a
    // uniform row. The paper updates ranges with this one.
    virtual void average_strategy(int node, std::vector<float>& probability) const = 0;
};

}  // namespace poker
