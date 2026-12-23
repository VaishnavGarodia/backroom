#include "abstraction/hand_index.h"

#include <algorithm>
#include <array>
#include <bit>

namespace poker {

namespace {

// n choose k, for the small values that occur here.
uint64_t choose(uint64_t n, uint64_t k) {
    if (k > n) return 0;
    uint64_t result = 1;
    for (uint64_t i = 0; i < k; ++i) result = result * (n - i) / (i + 1);
    return result;
}

// A suit's card counts per round, 4 bits each, first round most significant.
// Sorting suits by this key groups the interchangeable ones together.
struct Suit {
    uint32_t shape = 0;
    uint64_t index = 0;  // which ranks, among suits of this shape
};

// How many different rank choices a suit of this shape has.
uint64_t shape_size(uint32_t shape, int rounds) {
    uint64_t size = 1;
    int used = 0;
    for (int r = 0; r < rounds; ++r) {
        const int n = static_cast<int>(shape >> (4 * (rounds - 1 - r)) & 15);
        size *= choose(static_cast<uint64_t>(13 - used), static_cast<uint64_t>(n));
        used += n;
    }
    return size;
}

// Number of indices used by one assignment of shapes to suits (largest first).
uint64_t configuration_size(const std::array<uint32_t, 4>& shapes, int rounds) {
    uint64_t size = 1;
    for (int s = 0; s < 4;) {
        int same = 1;
        while (s + same < 4 && shapes[s + same] == shapes[s]) ++same;
        // `same` interchangeable suits: an unordered choice with repetition.
        size *= choose(shape_size(shapes[s], rounds) + same - 1, static_cast<uint64_t>(same));
        s += same;
    }
    return size;
}

uint64_t pack(const std::array<uint32_t, 4>& shapes) {
    return uint64_t{shapes[0]} << 48 | uint64_t{shapes[1]} << 32 | uint64_t{shapes[2]} << 16 | shapes[3];
}

}  // namespace

HandIndexer::HandIndexer(std::vector<int> cards_per_round) : cards_per_round_(std::move(cards_per_round)) {
    const int rounds = static_cast<int>(cards_per_round_.size());
    for (const int n : cards_per_round_) num_cards_ += n;

    // Every way to split each round's cards among the four suits.
    std::vector<std::array<uint32_t, 4>> all{{0, 0, 0, 0}};
    for (int r = 0; r < rounds; ++r) {
        std::vector<std::array<uint32_t, 4>> next;
        const int n = cards_per_round_[r];
        for (const auto& base : all) {
            for (int a = 0; a <= n; ++a)
            for (int b = 0; a + b <= n; ++b)
            for (int c = 0; a + b + c <= n; ++c) {
                const std::array<int, 4> add{a, b, c, n - a - b - c};
                std::array<uint32_t, 4> shapes;
                for (int s = 0; s < 4; ++s) shapes[s] = base[s] << 4 | static_cast<uint32_t>(add[s]);
                next.push_back(shapes);
            }
        }
        all = std::move(next);
    }
    for (const auto& shapes : all) {
        if (!std::is_sorted(shapes.begin(), shapes.end(), std::greater<>())) continue;
        const uint64_t count = configuration_size(shapes, rounds);
        if (count == 0) continue;  // more than 13 cards in a suit
        offsets_.emplace_back(pack(shapes), count);
    }
    std::sort(offsets_.begin(), offsets_.end());
    for (auto& [key, value] : offsets_) {
        const uint64_t count = value;
        value = size_;
        size_ += count;
    }
}

uint64_t HandIndexer::index(const Card* cards) const {
    const int rounds = static_cast<int>(cards_per_round_.size());
    std::array<std::array<uint16_t, kMaxRounds>, 4> ranks{};  // [suit][round] -> rank bits
    for (int r = 0, i = 0; r < rounds; ++r) {
        for (int k = 0; k < cards_per_round_[r]; ++k, ++i) {
            ranks[suit_of(cards[i])][r] |= static_cast<uint16_t>(1u << rank_of(cards[i]));
        }
    }

    std::array<Suit, 4> suits;
    for (int s = 0; s < 4; ++s) {
        uint32_t used = 0;
        for (int r = 0; r < rounds; ++r) {
            const uint32_t set = ranks[s][r];
            const int n = std::popcount(set);
            // Rank the set among all n-subsets of the ranks this suit has not
            // used in earlier rounds (colexicographic order).
            uint64_t position = 0;
            int i = 0;
            for (uint32_t rest = set; rest; rest &= rest - 1, ++i) {
                const int bit = std::countr_zero(rest);
                const int relabelled = bit - std::popcount(used & ((1u << bit) - 1));
                position += choose(static_cast<uint64_t>(relabelled), static_cast<uint64_t>(i + 1));
            }
            suits[s].index = suits[s].index * choose(static_cast<uint64_t>(13 - std::popcount(used)),
                                                     static_cast<uint64_t>(n)) + position;
            suits[s].shape = suits[s].shape << 4 | static_cast<uint32_t>(n);
            used |= set;
        }
    }
    std::sort(suits.begin(), suits.end(), [](const Suit& a, const Suit& b) {
        return a.shape != b.shape ? a.shape > b.shape : a.index < b.index;
    });

    uint64_t index = 0;
    for (int s = 0; s < 4;) {
        int same = 1;
        while (s + same < 4 && suits[s + same].shape == suits[s].shape) ++same;
        // Rank the sorted indices of the interchangeable suits as a multiset.
        uint64_t position = 0;
        for (int i = 0; i < same; ++i) {
            position += choose(suits[s + i].index + static_cast<uint64_t>(i), static_cast<uint64_t>(i + 1));
        }
        index = index * choose(shape_size(suits[s].shape, rounds) + same - 1, static_cast<uint64_t>(same)) + position;
        s += same;
    }

    const uint64_t key = pack({suits[0].shape, suits[1].shape, suits[2].shape, suits[3].shape});
    const auto found = std::lower_bound(offsets_.begin(), offsets_.end(), std::make_pair(key, uint64_t{0}));
    return found->second + index;
}

}  // namespace poker
