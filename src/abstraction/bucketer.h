#pragma once

#include "core/card.h"

namespace poker {

// Maps a player's cards on a betting round to a bucket. The trainer only
// ever sees bucket numbers.
class Bucketer {
public:
    virtual ~Bucketer() = default;
    virtual int num_buckets(int round) const = 0;
    // `board` holds the 0, 3, 4 or 5 board cards of `round`, in any order.
    virtual int bucket(int round, const Card* hole, const Card* board) const = 0;
};

}  // namespace poker
