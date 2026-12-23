#pragma once

// The paper's training schedule, restated in iterations. The paper gives it
// in minutes of an 8-day (11,520-minute) run on 64 cores; each phase keeps
// the same share of the run here, whatever the hardware.

#include <cstdint>
#include <limits>

#include "cfr/mccfr.h"
#include "game/hand_state.h"

namespace poker {

struct Schedule {
    MccfrConfig algorithm;
    int64_t total_iterations = 0;
    int64_t snapshot_start = 0;     // first snapshot of the later-round strategy
    int64_t snapshot_interval = 0;  // and one every this many iterations after
};

// `first_round` is the round the game begins on (first_round(game)): the
// paper keeps a true average strategy for its first round and snapshots for
// the rest, and in a bomb pot the first round is the flop.
inline Schedule paper_schedule(int64_t total_iterations, int64_t strategy_interval = 10000, int first_round = 0) {
    constexpr int64_t kRunMinutes = 11520;
    const auto minutes = [&](int64_t m) { return std::max<int64_t>(1, total_iterations * m / kRunMinutes); };
    Schedule s;
    s.total_iterations = total_iterations;
    s.algorithm.strategy_interval = strategy_interval;  // 10,000 in the paper
    s.algorithm.average_max_round = first_round;        // average strategy on the first round only
    s.algorithm.discount_interval = minutes(10);
    s.algorithm.discount_until = minutes(400);
    s.algorithm.prune_after = minutes(200);
    s.algorithm.explore_probability = 0.05;
    s.algorithm.prune_threshold = -300000000;
    s.algorithm.regret_floor = -310000000;
    s.snapshot_start = minutes(800);
    s.snapshot_interval = minutes(200);
    return s;
}

// The same schedule, but with the average strategy kept on every betting
// round and built as the other players act (MccfrConfig::
// average_when_others_act). No snapshots are taken: the average replaces
// them. Used for the two-player engines, where the average is what
// approaches equilibrium.
inline Schedule true_average_schedule(int64_t total_iterations) {
    Schedule s = paper_schedule(total_iterations);
    s.algorithm.average_when_others_act = true;
    s.algorithm.average_max_round = kNumStreets;
    s.snapshot_start = std::numeric_limits<int64_t>::max();
    s.snapshot_interval = std::numeric_limits<int64_t>::max();
    return s;
}

}  // namespace poker
