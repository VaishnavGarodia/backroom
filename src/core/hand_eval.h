#pragma once

#include <array>
#include <bit>
#include <cstdint>

#include "core/card.h"

namespace poker {

// A hand's strength as one integer: higher is better, equal means a tie.
// Bits 20+ hold the category; below that, up to five ranks in 4-bit fields,
// most significant first, in the order that breaks ties for that category.
using HandValue = uint32_t;

enum HandCategory : uint32_t {
    kHighCard = 0,
    kPair,
    kTwoPair,
    kTrips,
    kStraight,
    kFlush,
    kFullHouse,
    kQuads,
    kStraightFlush,
    kNumHandCategories
};

constexpr HandCategory category_of(HandValue v) { return static_cast<HandCategory>(v >> 20); }

namespace detail {

// For every 13-bit set of ranks: the top rank of the best straight it
// contains, or -1. The wheel (A-2-3-4-5) has top rank 3, the five.
constexpr std::array<int8_t, 1 << kNumRanks> build_straight_table() {
    std::array<int8_t, 1 << kNumRanks> table{};
    for (uint32_t mask = 0; mask < table.size(); ++mask) {
        int8_t best = -1;
        const uint32_t wheel = (1u << 12) | 0b1111u;
        if ((mask & wheel) == wheel) best = 3;
        for (int high = 4; high < kNumRanks; ++high) {
            const uint32_t run = 0b11111u << (high - 4);
            if ((mask & run) == run) best = static_cast<int8_t>(high);
        }
        table[mask] = best;
    }
    return table;
}

inline constexpr auto kStraightHigh = build_straight_table();

constexpr int top_rank(uint32_t mask) { return std::bit_width(mask) - 1; }

// Packs the n highest ranks of mask into 4-bit fields, the highest at `shift`.
constexpr uint32_t pack_top(uint32_t mask, int n, int shift) {
    uint32_t packed = 0;
    for (int i = 0; i < n; ++i, shift -= 4) {
        const int r = top_rank(mask);
        packed |= static_cast<uint32_t>(r) << shift;
        mask ^= 1u << r;
    }
    return packed;
}

}  // namespace detail

// Evaluates the best five-card hand from five to seven cards, given as one
// 13-bit rank set per suit.
constexpr HandValue evaluate_suit_masks(const std::array<uint16_t, kNumSuits>& suits) {
    using namespace detail;

    for (const uint32_t m : suits) {
        if (std::popcount(m) >= 5) {
            const int straight = kStraightHigh[m];
            if (straight >= 0) return (kStraightFlush << 20) | (static_cast<uint32_t>(straight) << 16);
            return (kFlush << 20) | pack_top(m, 5, 16);
        }
    }

    const uint32_t s = suits[0], h = suits[1], d = suits[2], c = suits[3];
    const uint32_t any = s | h | d | c;
    const uint32_t quads = s & h & d & c;
    const uint32_t odd = s ^ h ^ d ^ c;                            // held once or three times
    const uint32_t three_plus = ((s & h) | (d & c)) & ((s & d) | (h & c));
    const uint32_t trips = three_plus & ~quads;
    const uint32_t pairs = any & ~odd & ~quads;                    // held exactly twice

    if (quads) {
        const int q = top_rank(quads);
        const int kicker = top_rank(any & ~(1u << q));
        return (kQuads << 20) | (static_cast<uint32_t>(q) << 16) | (static_cast<uint32_t>(kicker) << 12);
    }
    if (trips) {
        const int t = top_rank(trips);
        const uint32_t pair_ranks = (pairs | trips) & ~(1u << t);
        if (pair_ranks) {
            return (kFullHouse << 20) | (static_cast<uint32_t>(t) << 16) |
                   (static_cast<uint32_t>(top_rank(pair_ranks)) << 12);
        }
    }
    if (const int straight = kStraightHigh[any]; straight >= 0) {
        return (kStraight << 20) | (static_cast<uint32_t>(straight) << 16);
    }
    if (trips) {
        const int t = top_rank(trips);
        return (kTrips << 20) | (static_cast<uint32_t>(t) << 16) | pack_top(any & ~(1u << t), 2, 12);
    }
    if (std::popcount(pairs) >= 2) {
        const int high = top_rank(pairs);
        const int low = top_rank(pairs & ~(1u << high));
        const int kicker = top_rank(any & ~(1u << high) & ~(1u << low));
        return (kTwoPair << 20) | (static_cast<uint32_t>(high) << 16) | (static_cast<uint32_t>(low) << 12) |
               (static_cast<uint32_t>(kicker) << 8);
    }
    if (pairs) {
        const int p = top_rank(pairs);
        return (kPair << 20) | (static_cast<uint32_t>(p) << 16) | pack_top(any & ~(1u << p), 3, 12);
    }
    return (kHighCard << 20) | pack_top(any, 5, 16);
}

// Evaluates five to seven cards.
constexpr HandValue evaluate(const Card* cards, int count) {
    std::array<uint16_t, kNumSuits> suits{};
    for (int i = 0; i < count; ++i) suits[suit_of(cards[i])] |= static_cast<uint16_t>(1u << rank_of(cards[i]));
    return evaluate_suit_masks(suits);
}

}  // namespace poker
