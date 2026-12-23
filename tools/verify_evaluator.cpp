// Checks the fast hand evaluator against the slow reference on every one of
// the 133,784,560 seven-card hands, and reports the evaluator's speed.
//
//   build/verify_evaluator

#include <array>
#include <chrono>
#include <cstdio>

#include "core/hand_eval.h"
#include "reference_eval.h"

int main() {
    using poker::Card;
    using Clock = std::chrono::steady_clock;

    long total = 0, mismatches = 0;
    std::array<long, poker::kNumHandCategories> by_category{};
    std::array<Card, 7> c{};

    const auto start = Clock::now();
    for (c[0] = 0; c[0] < 52; ++c[0])
    for (c[1] = c[0] + 1; c[1] < 52; ++c[1])
    for (c[2] = c[1] + 1; c[2] < 52; ++c[2])
    for (c[3] = c[2] + 1; c[3] < 52; ++c[3])
    for (c[4] = c[3] + 1; c[4] < 52; ++c[4])
    for (c[5] = c[4] + 1; c[5] < 52; ++c[5])
    for (c[6] = c[5] + 1; c[6] < 52; ++c[6]) {
        const poker::HandValue fast = poker::evaluate(c.data(), 7);
        const poker::HandValue slow = reference::evaluate7(c);
        ++total;
        ++by_category[poker::category_of(fast)];
        if (fast != slow && ++mismatches <= 10) {
            std::printf("MISMATCH fast=%x slow=%x:", fast, slow);
            for (Card card : c) std::printf(" %s", poker::card_to_string(card).c_str());
            std::printf("\n");
        }
    }
    const double compare_seconds = std::chrono::duration<double>(Clock::now() - start).count();

    // Time the fast evaluator alone over the same enumeration.
    const auto bench_start = Clock::now();
    unsigned long checksum = 0;
    for (c[0] = 0; c[0] < 52; ++c[0])
    for (c[1] = c[0] + 1; c[1] < 52; ++c[1])
    for (c[2] = c[1] + 1; c[2] < 52; ++c[2])
    for (c[3] = c[2] + 1; c[3] < 52; ++c[3])
    for (c[4] = c[3] + 1; c[4] < 52; ++c[4])
    for (c[5] = c[4] + 1; c[5] < 52; ++c[5])
    for (c[6] = c[5] + 1; c[6] < 52; ++c[6]) checksum += poker::evaluate(c.data(), 7);
    const double bench_seconds = std::chrono::duration<double>(Clock::now() - bench_start).count();

    static const char* names[] = {"high card", "pair", "two pair", "three of a kind", "straight",
                                  "flush", "full house", "four of a kind", "straight flush"};
    for (uint32_t i = 0; i < poker::kNumHandCategories; ++i) std::printf("%-16s %12ld\n", names[i], by_category[i]);
    std::printf("%ld hands compared in %.1f s, %ld mismatches\n", total, compare_seconds, mismatches);
    std::printf("fast evaluator alone: %.1f million hands per second (checksum %lu)\n",
                total / bench_seconds / 1e6, checksum);
    return mismatches == 0 ? 0 : 1;
}
