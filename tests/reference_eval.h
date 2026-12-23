#pragma once

// A slow, obviously-correct hand evaluator used only to check the fast one.
// It shares no logic with src/core/hand_eval.h: it ranks one five-card hand by
// sorting and counting, and a seven-card hand by trying all 21 five-card
// subsets. It produces the same HandValue encoding so results compare exactly.

#include <algorithm>
#include <array>

#include "core/card.h"
#include "core/hand_eval.h"

namespace reference {

inline poker::HandValue pack(poker::HandCategory category, std::initializer_list<int> ranks) {
    poker::HandValue value = category << 20;
    int shift = 16;
    for (int r : ranks) {
        value |= static_cast<poker::HandValue>(r) << shift;
        shift -= 4;
    }
    return value;
}

inline poker::HandValue evaluate5(const std::array<poker::Card, 5>& cards) {
    using namespace poker;
    std::array<int, 5> ranks;
    for (int i = 0; i < 5; ++i) ranks[i] = rank_of(cards[i]);
    std::sort(ranks.begin(), ranks.end(), std::greater<>());

    bool flush = true;
    for (int i = 1; i < 5; ++i) flush = flush && suit_of(cards[i]) == suit_of(cards[0]);

    bool distinct = true;
    for (int i = 1; i < 5; ++i) distinct = distinct && ranks[i] != ranks[i - 1];
    int straight_high = -1;
    if (distinct && ranks[0] - ranks[4] == 4) straight_high = ranks[0];
    if (distinct && ranks[0] == 12 && ranks[1] == 3 && ranks[4] == 0) straight_high = 3;  // A-5-4-3-2

    // Group equal ranks, largest group first, then higher rank first.
    std::array<std::pair<int, int>, 5> groups{};  // (count, rank)
    int num_groups = 0;
    for (int i = 0; i < 5;) {
        int j = i;
        while (j < 5 && ranks[j] == ranks[i]) ++j;
        groups[num_groups++] = {j - i, ranks[i]};
        i = j;
    }
    std::sort(groups.begin(), groups.begin() + num_groups, std::greater<>());

    if (straight_high >= 0 && flush) return pack(kStraightFlush, {straight_high});
    if (groups[0].first == 4) return pack(kQuads, {groups[0].second, groups[1].second});
    if (groups[0].first == 3 && groups[1].first == 2) return pack(kFullHouse, {groups[0].second, groups[1].second});
    if (flush) return pack(kFlush, {ranks[0], ranks[1], ranks[2], ranks[3], ranks[4]});
    if (straight_high >= 0) return pack(kStraight, {straight_high});
    if (groups[0].first == 3) return pack(kTrips, {groups[0].second, groups[1].second, groups[2].second});
    if (groups[0].first == 2 && groups[1].first == 2) {
        return pack(kTwoPair, {groups[0].second, groups[1].second, groups[2].second});
    }
    if (groups[0].first == 2) {
        return pack(kPair, {groups[0].second, groups[1].second, groups[2].second, groups[3].second});
    }
    return pack(kHighCard, {ranks[0], ranks[1], ranks[2], ranks[3], ranks[4]});
}

inline poker::HandValue evaluate7(const std::array<poker::Card, 7>& cards) {
    poker::HandValue best = 0;
    for (int skip_a = 0; skip_a < 7; ++skip_a) {
        for (int skip_b = skip_a + 1; skip_b < 7; ++skip_b) {
            std::array<poker::Card, 5> five;
            int k = 0;
            for (int i = 0; i < 7; ++i) {
                if (i != skip_a && i != skip_b) five[k++] = cards[i];
            }
            best = std::max(best, evaluate5(five));
        }
    }
    return best;
}

}  // namespace reference
