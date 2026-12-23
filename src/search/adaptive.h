#pragma once

// How long a search thinks, when it is allowed to decide for itself.
//
// A fixed time gives an easy decision and a hard one the same thought. Here a
// search runs for a minimum, then in further slices, each a quarter as long
// as everything before it, and stops once the strategy for the hand really
// held has stopped moving from one slice to the next, or the maximum is
// reached. The paper's bot took 1 to 33 seconds a search and does not say how
// it chose; this rule is ours.
//
// The function keeps no clock of its own: it asks for slices of a given
// length and adds them up, so it can be tested without waiting. A slice may
// return how long it really took, and that is then what is added: a solver
// whose passes wait on the disk cannot be stopped inside one, and a slice of
// it can take many times what it was asked to.

#include <algorithm>
#include <cmath>
#include <type_traits>
#include <utility>
#include <vector>

namespace poker {

struct AdaptiveBudget {
    double min_seconds = 0.5;
    double max_seconds = 3;
    // Settled when less than this much probability moved between two slices,
    // this many slices running.
    double stable_within = 0.03;
    int stable_checks = 2;
    // Each further slice is this share of everything before it.
    double growth = 0.25;
};

struct AdaptiveResult {
    double seconds = 0;    // asked for in all
    int slices = 0;
    bool settled = false;  // false: stopped by the maximum
    double last_moved = 1; // how much probability moved between the last two slices
};

// Runs one slice and says what it counts for: the time asked, or the time
// the slice says it took when that is more.
template <class Slice>
double adaptive_slice(Slice& slice, double seconds) {
    if constexpr (std::is_void_v<std::invoke_result_t<Slice&, double>>) {
        slice(seconds);
        return seconds;
    } else {
        return std::max(seconds, static_cast<double>(slice(seconds)));
    }
}

// `slice(seconds)` solves for that much longer. `read(strategy)` fills in the
// probabilities the hand held would be played with now.
template <class Slice, class Read>
AdaptiveResult adaptive_solve(const AdaptiveBudget& budget, Slice&& slice, Read&& read) {
    AdaptiveResult result;
    std::vector<double> before, now;
    result.seconds = adaptive_slice(slice, std::min(budget.min_seconds, budget.max_seconds));
    result.slices = 1;
    read(before);
    int calm = 0;
    while (result.seconds < budget.max_seconds - 1e-9) {
        const double next = std::min(std::max(result.seconds * budget.growth, 0.05), budget.max_seconds - result.seconds);
        result.seconds += adaptive_slice(slice, next);
        ++result.slices;
        read(now);
        double moved = now.size() == before.size() ? 0.0 : 1.0;
        if (now.size() == before.size()) {
            for (size_t a = 0; a < now.size(); ++a) moved += std::fabs(now[a] - before[a]) / 2;
        }
        result.last_moved = moved;
        calm = moved < budget.stable_within ? calm + 1 : 0;
        if (calm >= budget.stable_checks) {
            result.settled = true;
            return result;
        }
        std::swap(before, now);
    }
    return result;
}

}  // namespace poker
