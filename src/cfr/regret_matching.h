#pragma once

// The two small pieces of Algorithm 1 that the reference trainer
// (src/cfr/mccfr.h) and the full-scale trainer (src/blueprint/) must do in
// exactly the same way.

#include <algorithm>
#include <cstdint>

namespace poker {

// CALCULATE-STRATEGY: each action in proportion to its positive regret, or
// all actions equally when none is positive.
inline void regret_matching(const int32_t* regret, int num_actions, double* sigma) {
    double sum = 0;
    for (int a = 0; a < num_actions; ++a) sum += std::max(regret[a], 0);
    for (int a = 0; a < num_actions; ++a) {
        sigma[a] = sum > 0 ? std::max(regret[a], 0) / sum : 1.0 / num_actions;
    }
}

// Picks an action from `sigma` using one uniform number in [0, 1).
inline int sample_action(const double* sigma, int num_actions, double uniform) {
    for (int a = 0; a + 1 < num_actions; ++a) {
        if ((uniform -= sigma[a]) < 0) return a;
    }
    return num_actions - 1;
}

}  // namespace poker
