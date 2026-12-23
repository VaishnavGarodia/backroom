// Exhaustive check of the hand indexer: enumerates every real hand of a
// shape and confirms that the indices are used exactly once per suit-
// isomorphic class, with no gaps.
//
//   build/verify_hand_index            (flop, turn and river shapes; several minutes)

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <thread>
#include <vector>

#include "abstraction/hand_index.h"
#include "abstraction/parallel.h"

namespace {

using namespace poker;

// An independent canonical form: the smallest, over the 24 suit relabellings,
// of the hand written with each round sorted, packed into one number.
uint64_t canonical_code(const Card* hand, const std::vector<int>& rounds) {
    std::array<int, 4> suit{0, 1, 2, 3};
    uint64_t best = ~0ull;
    do {
        Card image[7];
        int begin = 0;
        uint64_t code = 0;
        for (const int n : rounds) {
            for (int i = 0; i < n; ++i) image[begin + i] = make_card(rank_of(hand[begin + i]), suit[suit_of(hand[begin + i])]);
            std::sort(image + begin, image + begin + n);
            for (int i = 0; i < n; ++i) code = code * 64 + image[begin + i] + 1;
            begin += n;
        }
        best = std::min(best, code);
    } while (std::next_permutation(suit.begin(), suit.end()));
    return best;
}

// Calls fn(hand) for every way to deal the rounds after the hole cards.
template <class Fn>
void deal(Card* hand, uint64_t used, const std::vector<int>& rounds, size_t round, int position, int in_round, int first, Fn& fn) {
    if (round == rounds.size()) return fn(hand);
    if (in_round == rounds[round]) return deal(hand, used, rounds, round + 1, position, 0, 0, fn);
    for (int c = first; c < kNumCards; ++c) {
        if (used >> c & 1) continue;
        hand[position] = static_cast<Card>(c);
        deal(hand, used | 1ull << c, rounds, round, position + 1, in_round + 1, c + 1, fn);
    }
}

bool verify(const std::vector<int>& rounds, int threads) {
    const HandIndexer indexer(rounds);
    std::vector<std::atomic<uint64_t>> owner(indexer.size());
    std::atomic<uint64_t> hands{0}, conflicts{0};
    std::vector<std::array<Card, 2>> holes;
    for (int a = 0; a < kNumCards; ++a) {
        for (int b = a + 1; b < kNumCards; ++b) holes.push_back({static_cast<Card>(a), static_cast<Card>(b)});
    }
    parallel_for(holes.size(), threads, 1, [&](size_t begin, size_t end, int) {
        for (size_t h = begin; h < end; ++h) {
            Card hand[7] = {holes[h][0], holes[h][1]};
            uint64_t count = 0, bad = 0;
            auto visit = [&](const Card* dealt) {
                ++count;
                const uint64_t index = indexer.index(dealt);
                if (index >= indexer.size()) return void(++bad);
                const uint64_t code = canonical_code(dealt, rounds);
                uint64_t expected = 0;
                // The first hand to reach an index claims it; every later one must be the same class.
                if (!owner[index].compare_exchange_strong(expected, code) && expected != code) ++bad;
            };
            deal(hand, 1ull << hand[0] | 1ull << hand[1], rounds, 1, 2, 0, 0, visit);
            hands += count;
            conflicts += bad;
        }
    });
    // Every index claimed, and no class claimed two indices.
    std::vector<uint64_t> codes(indexer.size());
    uint64_t unused = 0;
    for (size_t i = 0; i < codes.size(); ++i) unused += (codes[i] = owner[i].load()) == 0;
    std::sort(codes.begin(), codes.end());
    const bool distinct = std::adjacent_find(codes.begin(), codes.end()) == codes.end();
    const bool ok = conflicts == 0 && unused == 0 && distinct;
    std::printf("shape {");
    for (size_t i = 0; i < rounds.size(); ++i) std::printf("%s%d", i ? ", " : "", rounds[i]);
    std::printf("}: %llu real hands -> %llu indices, %llu conflicts, %llu unused, classes %s  %s\n",
                static_cast<unsigned long long>(hands.load()), static_cast<unsigned long long>(indexer.size()),
                static_cast<unsigned long long>(conflicts.load()), static_cast<unsigned long long>(unused),
                distinct ? "distinct" : "REPEATED", ok ? "ok" : "FAIL");
    std::fflush(stdout);
    return ok;
}

}  // namespace

int main() {
    const int threads = static_cast<int>(std::max(1u, std::thread::hardware_concurrency()));
    bool ok = true;
    // The two shapes whose size the supplement states and that are small
    // enough to enumerate, then the order-free shapes the bucket tables use.
    for (const std::vector<int>& rounds : {std::vector<int>{2, 3}, {2, 3, 1}, {2, 4}, {2, 5}}) ok = verify(rounds, threads) && ok;
    std::printf("{2, 3, 1, 1}: size %llu (56 billion real hands; checked by size and by random relabelling in the tests)\n",
                static_cast<unsigned long long>(HandIndexer({2, 3, 1, 1}).size()));
    return ok ? 0 : 1;
}
