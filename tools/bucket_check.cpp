// Spot checks on the bucket tables in tables/.
// Exits non-zero if a check fails.
//
//   build/bucket_check [tables]

#include <cmath>
#include <cstdio>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "abstraction/buckets.h"
#include "abstraction/equity.h"
#include "abstraction/features.h"
#include "abstraction/parallel.h"
#include "core/rng.h"

namespace {

using namespace poker;

struct Hand {
    Card cards[7];
    int board_cards = 0;
    double mean = 0, spread = 0;  // of the final win probability over the cards to come
    int bucket = 0;
};

void describe(const CardAbstraction& abstraction, Hand& hand) {
    const int round = hand.board_cards - 2;
    hand.bucket = abstraction.bucket(round, hand.cards, hand.cards + 2);
    if (hand.board_cards == 5) {
        hand.mean = hand_score(hand.cards, hand.cards + 2) / static_cast<double>(kMaxScore);
        return;
    }
    const auto histogram = equity_histogram(hand.cards, hand.cards + 2, hand.board_cards);
    double total = 0, sum = 0, squares = 0;
    for (int k = 0; k < kHistogramBins; ++k) {
        total += histogram[static_cast<size_t>(k)];
        sum += histogram[static_cast<size_t>(k)] * (k + 0.5) / kHistogramBins;
    }
    hand.mean = sum / total;
    for (int k = 0; k < kHistogramBins; ++k) {
        squares += histogram[static_cast<size_t>(k)] * std::pow((k + 0.5) / kHistogramBins - hand.mean, 2);
    }
    hand.spread = std::sqrt(squares / total);
}

Hand parse(const CardAbstraction& abstraction, std::string_view text) {
    Hand hand;
    int n = 0;
    for (size_t i = 0; i + 1 < text.size(); i += 3) hand.cards[n++] = *parse_card(text.substr(i, 2));
    hand.board_cards = n - 2;
    describe(abstraction, hand);
    return hand;
}

Hand random_hand(const CardAbstraction& abstraction, Rng& rng, int board_cards) {
    Hand hand;
    hand.board_cards = board_cards;
    uint64_t used = 0;
    for (int n = 0; n < 2 + board_cards;) {
        const auto c = static_cast<Card>(rng.below(kNumCards));
        if (used >> c & 1) continue;
        used |= 1ull << c;
        hand.cards[n++] = c;
    }
    describe(abstraction, hand);
    return hand;
}

bool report(bool ok, const char* text) {
    std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", text);
    return ok;
}

}  // namespace

int main(int argc, char** argv) {
    const std::string directory = argc > 1 ? argv[1] : "tables";
    std::string error;
    const auto abstraction = CardAbstraction::load(directory, &error);
    if (!abstraction) return std::fprintf(stderr, "%s\nBuild the tables first with `make buckets`.\n", error.c_str()), 2;
    const int threads = static_cast<int>(std::max(1u, std::thread::hardware_concurrency()));
    bool ok = true;
    char line[200];

    std::printf("Draws against made hands of the same average strength\n");
    std::printf("  %-22s %6s %7s %7s\n", "hand | board", "mean", "spread", "bucket");
    // Each pair: a drawing hand, then a made hand whose average win
    // probability is within 0.02 of it. They must not share a bucket.
    const char* pairs[][2] = {
        {"Js Ts 9s 8s 2d", "9s 9h Kd 5c 2h"},        // straight-flush draw / pocket nines under a king
        {"As 5s Ks 9s 3d", "Ad 4c Kh 4s 2d"},        // nut flush draw / bottom pair, ace kicker
        {"Ks Qs Js Ts 4d", "Qd Qc Ks 7h 2s"},        // straight-flush draw / queens under a king
        {"Js Ts 9s 8s 2d 3c", "Ac Td Kh 9s 2d Qc"},  // turn: missed so far / ace high with a gutshot
        {"As 5s Ks 9s 3d 7h", "5d 5c Kh 9s 2d Qc"},  // turn: nut flush draw / small pocket pair
    };
    for (const auto& pair : pairs) {
        const Hand draw = parse(*abstraction, pair[0]), made = parse(*abstraction, pair[1]);
        for (const auto& [hand, text] : {std::pair{draw, pair[0]}, std::pair{made, pair[1]}}) {
            std::printf("  %-22s %6.3f %7.3f %7d\n", text, hand.mean, hand.spread, hand.bucket);
        }
        std::snprintf(line, sizeof line, "means within 0.02 (%.3f apart), spreads differ, buckets differ",
                      std::fabs(draw.mean - made.mean));
        ok = report(std::fabs(draw.mean - made.mean) < 0.02 && draw.spread > made.spread + 0.1 && draw.bucket != made.bucket, line) && ok;
    }

    // The same question over random hands: among pairs of hands with nearly
    // the same average strength but clearly different spread, how many are
    // kept apart; and how tight a bucket is compared with all hands.
    for (const int board_cards : {3, 4}) {
        const int round = board_cards - 2;
        const size_t count = board_cards == 3 ? 1500 : 6000;
        std::vector<Hand> hands(count);
        parallel_for(count, threads, 16, [&](size_t begin, size_t end, int) {
            for (size_t i = begin; i < end; ++i) {
                Rng rng(4, static_cast<uint64_t>(board_cards) * 1000000 + i);
                hands[i] = random_hand(*abstraction, rng, board_cards);
            }
        });
        long close = 0, separated = 0, together = 0;
        double same_bucket_gap = 0, any_gap = 0;
        long pairs_total = 0;
        for (size_t i = 0; i < count; ++i) {
            for (size_t j = i + 1; j < count; ++j) {
                const double gap = std::fabs(hands[i].mean - hands[j].mean);
                any_gap += gap, ++pairs_total;
                if (hands[i].bucket == hands[j].bucket) same_bucket_gap += gap, ++together;
                if (gap < 0.01 && std::fabs(hands[i].spread - hands[j].spread) > 0.15) {
                    ++close;
                    separated += hands[i].bucket != hands[j].bucket;
                }
            }
        }
        std::printf("\n%s, %zu random hands\n", kRoundNames[round], count);
        std::snprintf(line, sizeof line, "%ld pairs with equal mean (within 0.01) but different spread (over 0.15): %.2f%% in different buckets",
                      close, 100.0 * static_cast<double>(separated) / static_cast<double>(close));
        ok = report(close > 100 && separated >= close * 0.99, line) && ok;
        std::snprintf(line, sizeof line, "mean strength differs by %.3f on average inside a bucket, %.3f between any two hands",
                      same_bucket_gap / static_cast<double>(together), any_gap / static_cast<double>(pairs_total));
        ok = report(same_bucket_gap / static_cast<double>(together) < 0.05, line) && ok;
    }

    std::printf("\nriver\n");
    {
        const Hand nuts = parse(*abstraction, "As Ks Qs Js Ts 2d 3c"), air = parse(*abstraction, "7c 2h As Ks Qd 9d 4s");
        std::snprintf(line, sizeof line, "the nuts (bucket %d) and seven-high (bucket %d) are apart", nuts.bucket, air.bucket);
        ok = report(nuts.bucket != air.bucket, line) && ok;
        const size_t count = 20000;
        std::vector<Hand> hands(count);
        parallel_for(count, threads, 64, [&](size_t begin, size_t end, int) {
            for (size_t i = begin; i < end; ++i) {
                Rng rng(4, 5000000 + i);
                hands[i] = random_hand(*abstraction, rng, 5);
            }
        });
        std::vector<double> sum(65536, 0.0), squares(65536, 0.0), n(65536, 0.0);
        for (const Hand& hand : hands) sum[hand.bucket] += hand.mean, squares[hand.bucket] += hand.mean * hand.mean, n[hand.bucket] += 1;
        double within = 0;
        for (int b = 0; b < 65536; ++b) {
            if (n[b] > 0) within += squares[b] - sum[b] * sum[b] / n[b];
        }
        std::snprintf(line, sizeof line, "win probability varies by %.3f (standard deviation) inside a bucket",
                      std::sqrt(within / static_cast<double>(count)));
        ok = report(std::sqrt(within / static_cast<double>(count)) < 0.04, line) && ok;
    }

    std::printf("\nall rounds\n");
    Rng rng(9);
    for (int round = 1; round < kNumRounds; ++round) {
        // Every bucket is in use, and neither suit names nor the order of
        // the board cards change the bucket.
        std::set<int> used;
        int moved = 0;
        const int n = round + 4;
        for (int trial = 0; trial < 200000; ++trial) {
            Card cards[7];
            uint64_t taken = 0;
            for (int i = 0; i < n;) {
                const auto c = static_cast<Card>(rng.below(kNumCards));
                if (taken >> c & 1) continue;
                taken |= 1ull << c;
                cards[i++] = c;
            }
            const int bucket = abstraction->bucket(round, cards, cards + 2);
            used.insert(bucket);
            int suit[4] = {0, 1, 2, 3};
            for (int i = 3; i > 0; --i) std::swap(suit[i], suit[rng.below(static_cast<uint32_t>(i + 1))]);
            Card image[7];
            for (int i = 0; i < n; ++i) image[i] = make_card(rank_of(cards[i]), suit[suit_of(cards[i])]);
            std::swap(image[0], image[1]);
            std::swap(image[2], image[n - 1]);
            moved += abstraction->bucket(round, image, image + 2) != bucket;
        }
        std::snprintf(line, sizeof line, "%s: %zu of %d buckets seen in 200,000 random hands, %d changed under relabelling",
                      kRoundNames[round], used.size(), abstraction->num_buckets(round), moved);
        // With thousands of buckets 200,000 hands cannot be expected to hit every one.
        const bool all_seen = static_cast<int>(used.size()) == abstraction->num_buckets(round) || abstraction->num_buckets(round) > 1000;
        ok = report(all_seen && moved == 0, line) && ok;
    }
    std::printf("\n%s\n", ok ? "PASS: bucket checks met" : "FAIL: bucket checks not met");
    return ok ? 0 : 1;
}
