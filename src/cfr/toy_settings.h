#pragma once

// Training settings for the toy games, shared by the tests and the tools.

#include <cstdint>
#include <vector>

#include "cfr/mccfr.h"

namespace poker {

// The paper's schedule shrunk to a run of `iterations` iterations, keeping
// each phase at the same share of the run as in the paper's 8 days
// (11,520 minutes): discount every 10 minutes for the first 400, prune from
// minute 200. The paper's prune threshold is far below anything a toy game
// reaches, so it is rescaled to the payoff size; see docs/settings.md.
inline MccfrConfig toy_paper_config(int64_t iterations, int chips_per_ante) {
    MccfrConfig c;
    c.strategy_interval = 1;
    c.average_max_round = 1 << 20;
    c.discount_interval = std::max<int64_t>(1, iterations * 10 / 11520);
    c.discount_until = iterations * 400 / 11520;
    c.prune_after = iterations * 200 / 11520;
    c.prune_threshold = -300 * chips_per_ante;
    c.regret_floor = -310 * chips_per_ante;
    return c;
}

// 100, 200, 500, 1000, ... up to `iterations`.
inline std::vector<int64_t> toy_checkpoints(int64_t iterations) {
    std::vector<int64_t> out;
    for (int64_t decade = 100; decade <= iterations; decade *= 10) {
        for (const int64_t step : {1, 2, 5}) {
            if (decade * step <= iterations) out.push_back(decade * step);
        }
    }
    if (out.empty() || out.back() != iterations) out.push_back(iterations);
    return out;
}

}  // namespace poker
