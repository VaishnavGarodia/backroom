#pragma once

// The betting tree the blueprint trainer learns on, built as it is explored.
// A node is one betting sequence. Memory for a sequence's regrets is taken
// only when the sequence is first reached (supplement, "Memory usage").

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <vector>

#include "game/hand_state.h"

namespace poker {

struct Node {
    uint8_t terminal = 0;
    uint8_t player = 0;       // who acts here
    uint8_t street = 0;
    uint8_t num_actions = 0;
};

// The hand is over: what each seat put in and who folded.
struct TerminalNode : Node {
    uint8_t showdown = 0;
    uint32_t folded = 0;
    int32_t committed[kMaxSeats] = {};
};

struct DecisionNode : Node {
    uint8_t has_fold = 0;             // action 0 is a fold
    uint16_t terminal_children = 0;   // bit a set: action a ends the hand
    int32_t committed = 0;            // chips the acting player has in
    // regret[bucket * num_actions + action]: 4-byte integers. They are read
    // and written by many threads at once without locking; an update lost
    // now and then is harmless.
    std::atomic<int32_t>* regret = nullptr;
    // The supplement's phi, kept for the first betting round only.
    std::atomic<float>* average = nullptr;
    std::atomic<Node*> child[1];      // really num_actions entries
};

// Hands out zeroed memory from large blocks and never gives it back. Each
// trainer thread owns one, so allocation needs no locking.
class Arena {
public:
    explicit Arena(size_t block_bytes = size_t{64} << 20) : block_bytes_(block_bytes) {}
    Arena(Arena&& other) noexcept
        : block_bytes_(other.block_bytes_), blocks_(std::move(other.blocks_)), cursor_(other.cursor_), end_(other.end_),
          used_(other.used_) {
        other.blocks_.clear();
    }
    Arena(const Arena&) = delete;
    ~Arena() {
        for (void* block : blocks_) std::free(block);
    }

    void* allocate(size_t bytes) {
        bytes = (bytes + 7) & ~size_t{7};
        if (cursor_ + bytes > end_) {
            const size_t size = bytes > block_bytes_ ? bytes : block_bytes_;
            cursor_ = static_cast<char*>(std::calloc(size, 1));
            if (!cursor_) std::abort();
            end_ = cursor_ + size;
            blocks_.push_back(cursor_);
        }
        void* out = cursor_;
        cursor_ += bytes;
        used_ += bytes;
        return out;
    }

    size_t used() const { return used_; }

private:
    size_t block_bytes_;
    std::vector<void*> blocks_;
    char* cursor_ = nullptr;
    char* end_ = nullptr;
    size_t used_ = 0;
};

}  // namespace poker
