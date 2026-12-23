#include "abstraction/tree_size.h"

#include <map>
#include <vector>

namespace poker {

namespace {

struct Counts {
    std::array<uint64_t, kNumStreets> decisions{}, actions{}, terminals{};
    void add(const Counts& other) {
        for (int s = 0; s < kNumStreets; ++s) {
            decisions[s] += other.decisions[s];
            actions[s] += other.actions[s];
            terminals[s] += other.terminals[s];
        }
    }
};

struct Counter {
    const BetMenu& menu;
    bool reuse;
    std::map<std::vector<int>, Counts> seen;

    // `street` is the round the last action was taken in: a hand that ends
    // is counted in the round where the final action happened.
    Counts count(const HandState& state, int street) {
        Counts result;
        if (state.is_terminal()) {
            result.terminals[street] = 1;
            return result;
        }
        // Reuse is keyed on the state at the start of a betting round. There
        // are few of those, and each stands for a whole subtree.
        const bool round_start = reuse && state.street() != street;
        std::vector<int> key;
        if (round_start) {
            state.append_key(key);
            if (const auto found = seen.find(key); found != seen.end()) return found->second;
        }
        std::vector<Action> actions;
        menu.actions(state, actions);
        result.decisions[state.street()] = 1;
        result.actions[state.street()] = actions.size();
        for (const Action action : actions) {
            HandState next = state;
            next.apply(action);
            result.add(count(next, state.street()));
        }
        if (round_start) seen.emplace(std::move(key), result);
        return result;
    }
};

TreeSize run(const GameConfig& game, const BetMenu& menu, bool reuse) {
    Counter counter{menu, reuse, {}};
    const Counts counts = counter.count(HandState(game), 0);
    TreeSize size;
    size.decisions = counts.decisions;
    size.actions = counts.actions;
    size.terminals = counts.terminals;
    size.distinct_states = counter.seen.size();
    return size;
}

}  // namespace

TreeSize count_tree(const GameConfig& game, const BetMenu& menu) { return run(game, menu, true); }
TreeSize count_tree_slowly(const GameConfig& game, const BetMenu& menu) { return run(game, menu, false); }

}  // namespace poker
