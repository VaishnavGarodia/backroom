#include "search/subgame_buckets.h"

#include <algorithm>
#include <cmath>
#include <thread>

#include "core/hand_eval.h"

namespace poker {

namespace {

constexpr int kH = kNumHoleCardPairs;

// Cuts weighted values into `buckets` groups of equal weight: bucket[i] for
// item i. Equal values always share a bucket.
void equal_shares(const std::vector<float>& value, const std::vector<float>& weight, const std::vector<uint32_t>& items, int buckets,
                  std::vector<int16_t>& bucket) {
    std::vector<uint32_t> sorted = items;
    std::sort(sorted.begin(), sorted.end(), [&](uint32_t a, uint32_t b) { return value[a] < value[b]; });
    double total = 0;
    for (const uint32_t i : sorted) total += weight[i];
    double seen = 0;
    int current = 0;
    for (size_t k = 0; k < sorted.size(); ++k) {
        const uint32_t i = sorted[k];
        if (k > 0 && value[i] != value[sorted[k - 1]]) {
            current = total > 0 ? std::min(buckets - 1, static_cast<int>(seen / total * buckets)) : 0;
        }
        bucket[i] = static_cast<int16_t>(current);
        seen += weight[i];
    }
}

}  // namespace

SubgameBuckets::SubgameBuckets(const Card* board, int board_cards, const std::vector<Range>& ranges, int buckets, int threads)
    : root_street_(board_cards == 3 ? 1 : 2) {
    const auto& pairs = hole_pairs();
    uint64_t board_mask = 0;
    for (int i = 0; i < board_cards; ++i) board_mask |= 1ull << board[i];

    // The hands the players can hold between them. Every possible hand keeps
    // a little weight so that it lands in a sensible bucket.
    std::vector<float> pooled(kH, 0.0f);
    for (const Range& range : ranges) {
        const float top = *std::max_element(range.begin(), range.end());
        if (top <= 0) continue;
        for (int h = 0; h < kH; ++h) pooled[static_cast<size_t>(h)] += range[static_cast<size_t>(h)] / top;
    }
    for (int h = 0; h < kH; ++h) {
        const auto& pair = pairs[static_cast<size_t>(h)];
        const bool blocked = (board_mask >> pair[0] & 1) || (board_mask >> pair[1] & 1);
        pooled[static_cast<size_t>(h)] = blocked ? 0.0f : pooled[static_cast<size_t>(h)] + 0.02f;
    }

    // Every way the board can finish, and the chance of winning for every hand on each.
    struct Runout { Card turn, river; };
    std::vector<Runout> runouts;
    if (root_street_ == 1) {
        for (int t = 0; t < kNumCards; ++t) {
            if (board_mask >> t & 1) continue;
            for (int r = t + 1; r < kNumCards; ++r) {
                if (board_mask >> r & 1) continue;
                runout_[static_cast<size_t>(t)][static_cast<size_t>(r)] = runout_[static_cast<size_t>(r)][static_cast<size_t>(t)] = static_cast<int16_t>(runouts.size());
                runouts.push_back({static_cast<Card>(t), static_cast<Card>(r)});
            }
        }
    } else {
        // From the turn a runout is one river card, filed under the card itself.
        for (int r = 0; r < kNumCards; ++r) runouts.push_back({board[3], static_cast<Card>(r)});
    }
    const size_t rows = runouts.size();
    std::vector<float> chance(rows * kH, -1.0f);  // -1: the hand holds a board card
    const auto work = [&](size_t from, size_t to) {
        std::vector<std::pair<uint32_t, uint16_t>> ranked;
        Card cards[7];
        for (size_t row = from; row < to; ++row) {
            const Runout& run = runouts[row];
            if (root_street_ == 2 && (board_mask >> run.river & 1)) continue;
            const uint64_t mask = board_mask | 1ull << run.turn | 1ull << run.river;
            std::copy(board, board + 3, cards + 2);
            cards[5] = run.turn, cards[6] = run.river;
            ranked.clear();
            for (int h = 0; h < kH; ++h) {
                const auto& pair = pairs[static_cast<size_t>(h)];
                if ((mask >> pair[0] & 1) || (mask >> pair[1] & 1)) continue;
                cards[0] = pair[0], cards[1] = pair[1];
                ranked.emplace_back(evaluate(cards, 7), static_cast<uint16_t>(h));
            }
            std::sort(ranked.begin(), ranked.end());
            // Weight of the weaker and of the stronger hands that share no
            // card with this one: one sweep up, one down.
            float* out = chance.data() + row * kH;
            std::vector<float> weaker(ranked.size()), stronger(ranked.size());
            for (int pass = 0; pass < 2; ++pass) {
                float sum = 0;
                float by_card[kNumCards] = {};
                const size_t n = ranked.size();
                for (size_t step = 0; step < n;) {
                    size_t i = pass == 0 ? step : n - 1 - step, j = i;
                    size_t group = 1;
                    while (step + group < n && ranked[pass == 0 ? step + group : n - 1 - step - group].first == ranked[i].first) ++group;
                    for (size_t g = 0; g < group; ++g) {
                        j = pass == 0 ? step + g : n - 1 - step - g;
                        const auto& pair = pairs[ranked[j].second];
                        (pass == 0 ? weaker : stronger)[j] = sum - by_card[pair[0]] - by_card[pair[1]];
                    }
                    for (size_t g = 0; g < group; ++g) {
                        j = pass == 0 ? step + g : n - 1 - step - g;
                        const auto& pair = pairs[ranked[j].second];
                        const float w = pooled[ranked[j].second];
                        sum += w, by_card[pair[0]] += w, by_card[pair[1]] += w;
                    }
                    step += group;
                }
            }
            float total = 0;
            float by_card[kNumCards] = {};
            for (const auto& [strength, h] : ranked) total += pooled[h], by_card[pairs[h][0]] += pooled[h], by_card[pairs[h][1]] += pooled[h];
            for (size_t i = 0; i < ranked.size(); ++i) {
                const uint16_t h = ranked[i].second;
                const float all = total - by_card[pairs[h][0]] - by_card[pairs[h][1]];  // the others, this hand not among them
                const float equal = all - weaker[i] - stronger[i];
                out[h] = all > 0 ? (weaker[i] + equal / 2) / all : 0.5f;
            }
        }
    };
    const int workers = std::max(1, std::min(threads, 16));
    std::vector<std::thread> running;
    for (int t = 1; t < workers; ++t) running.emplace_back(work, rows * static_cast<size_t>(t) / workers, rows * static_cast<size_t>(t + 1) / workers);
    work(0, rows / static_cast<size_t>(workers));
    for (std::thread& thread : running) thread.join();

    // River: equal shares of the hands by chance of winning.
    river_buckets_ = buckets;
    river_.assign(rows * kH, 0);
    {
        std::vector<float> weight(rows * kH, 0.0f);
        std::vector<uint32_t> items;
        for (size_t row = 0; row < rows; ++row) {
            for (int h = 0; h < kH; ++h) {
                const size_t i = row * kH + static_cast<size_t>(h);
                if (chance[i] < 0) continue;
                weight[i] = pooled[static_cast<size_t>(h)];
                items.push_back(static_cast<uint32_t>(i));
            }
        }
        equal_shares(chance, weight, items, buckets, river_);
    }
    if (root_street_ != 1) return;

    // Turn: by the average over the river cards, then by the swing.
    const int by_swing = std::max(1, static_cast<int>(std::lround(std::sqrt(buckets / 5.0))));
    const int by_average = std::max(1, buckets / by_swing);
    turn_buckets_ = by_average * by_swing;
    turn_.assign(static_cast<size_t>(kNumCards) * kH, 0);
    std::vector<float> average(static_cast<size_t>(kNumCards) * kH, 0.0f), swing(static_cast<size_t>(kNumCards) * kH, 0.0f), weight(static_cast<size_t>(kNumCards) * kH, 0.0f);
    std::vector<uint32_t> items;
    for (int t = 0; t < kNumCards; ++t) {
        if (board_mask >> t & 1) continue;
        for (int h = 0; h < kH; ++h) {
            const auto& pair = pairs[static_cast<size_t>(h)];
            if (pooled[static_cast<size_t>(h)] <= 0 || pair[0] == t || pair[1] == t) continue;
            double sum = 0, squares = 0;
            int count = 0;
            for (int r = 0; r < kNumCards; ++r) {
                if (r == t || (board_mask >> r & 1) || pair[0] == r || pair[1] == r) continue;
                const float c = chance[static_cast<size_t>(runout_[static_cast<size_t>(t)][static_cast<size_t>(r)]) * kH + static_cast<size_t>(h)];
                sum += c, squares += static_cast<double>(c) * c, ++count;
            }
            const size_t i = static_cast<size_t>(t) * kH + static_cast<size_t>(h);
            const double mean = sum / count;
            average[i] = static_cast<float>(mean);
            swing[i] = static_cast<float>(std::sqrt(std::max(0.0, squares / count - mean * mean)));
            weight[i] = pooled[static_cast<size_t>(h)];
            items.push_back(static_cast<uint32_t>(i));
        }
    }
    std::vector<int16_t> slice(average.size(), 0), within(average.size(), 0);
    equal_shares(average, weight, items, by_average, slice);
    std::vector<std::vector<uint32_t>> members(static_cast<size_t>(by_average));
    for (const uint32_t i : items) members[static_cast<size_t>(slice[i])].push_back(i);
    for (int s = 0; s < by_average; ++s) {
        equal_shares(swing, weight, members[static_cast<size_t>(s)], by_swing, within);
        for (const uint32_t i : members[static_cast<size_t>(s)]) turn_[i] = static_cast<int16_t>(s * by_swing + within[i]);
    }
}

}  // namespace poker
