#pragma once

#include <cstdint>

namespace poker {

// SplitMix64: used only to expand one 64-bit seed into generator state.
inline uint64_t splitmix64(uint64_t& state) {
    uint64_t z = (state += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

// xoshiro256**: fast, small-state generator. Every trainer thread owns one,
// seeded from (run seed, thread id), so a run is repeatable from its seed.
class Rng {
public:
    explicit Rng(uint64_t seed) {
        uint64_t sm = seed;
        for (auto& word : s_) word = splitmix64(sm);
    }

    Rng(uint64_t run_seed, uint64_t stream) : Rng(run_seed ^ (0xD1B54A32D192ED03ULL * (stream + 1))) {}

    uint64_t next() {
        const uint64_t result = rotl(s_[1] * 5, 7) * 9;
        const uint64_t t = s_[1] << 17;
        s_[2] ^= s_[0];
        s_[3] ^= s_[1];
        s_[1] ^= s_[2];
        s_[0] ^= s_[3];
        s_[2] ^= t;
        s_[3] = rotl(s_[3], 45);
        return result;
    }

    // Uniform integer in [0, bound), without modulo bias (Lemire's method).
    uint32_t below(uint32_t bound) {
        uint64_t m = static_cast<uint64_t>(static_cast<uint32_t>(next() >> 32)) * bound;
        uint32_t low = static_cast<uint32_t>(m);
        if (low < bound) {
            const uint32_t threshold = (0u - bound) % bound;
            while (low < threshold) {
                m = static_cast<uint64_t>(static_cast<uint32_t>(next() >> 32)) * bound;
                low = static_cast<uint32_t>(m);
            }
        }
        return static_cast<uint32_t>(m >> 32);
    }

    // Uniform double in [0, 1).
    double uniform() { return static_cast<double>(next() >> 11) * 0x1.0p-53; }

private:
    static uint64_t rotl(uint64_t x, int k) { return (x << k) | (x >> (64 - k)); }
    uint64_t s_[4];
};

}  // namespace poker
