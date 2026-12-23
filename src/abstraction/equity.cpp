#include "abstraction/equity.h"

#include <algorithm>

namespace poker {

namespace {

// Johanson et al. 2013, Table 1, with clusters numbered from 1 as printed.
// Rows and columns run from deuce to ace. Above the diagonal the hand is
// suited (row = lower rank), below it unsuited (row = higher rank).
constexpr uint8_t kClusterTable[13][13] = {
    {4, 1, 1, 1, 1, 1, 2, 2, 2, 4, 4, 4, 6},
    {1, 6, 1, 1, 1, 1, 2, 2, 3, 4, 4, 6, 6},
    {1, 1, 6, 1, 1, 2, 2, 2, 3, 4, 4, 6, 6},
    {1, 1, 1, 6, 3, 3, 3, 3, 3, 4, 4, 6, 6},
    {1, 1, 1, 1, 7, 3, 3, 3, 3, 4, 5, 6, 6},
    {1, 1, 1, 2, 3, 7, 3, 3, 5, 5, 5, 6, 7},
    {1, 1, 2, 2, 3, 3, 8, 3, 5, 5, 5, 6, 7},
    {2, 2, 2, 2, 3, 3, 3, 8, 5, 5, 5, 7, 7},
    {2, 2, 2, 2, 3, 3, 3, 5, 8, 5, 7, 7, 7},
    {2, 2, 4, 4, 4, 4, 5, 5, 5, 8, 7, 7, 7},
    {4, 4, 4, 4, 4, 4, 5, 5, 5, 5, 8, 7, 7},
    {4, 4, 4, 6, 6, 6, 6, 6, 7, 7, 7, 8, 7},
    {6, 6, 6, 6, 6, 6, 6, 7, 7, 7, 7, 7, 8},
};

}  // namespace

int opponent_cluster(Card a, Card b) {
    const int low = std::min(rank_of(a), rank_of(b)), high = std::max(rank_of(a), rank_of(b));
    const bool suited = suit_of(a) == suit_of(b);
    return (suited ? kClusterTable[low][high] : kClusterTable[high][low]) - 1;
}

void fill_river_table(const Card* board, RiverTable& table) {
    std::array<uint16_t, kNumSuits> suits{};
    uint64_t used = 0;
    for (int i = 0; i < 5; ++i) {
        suits[suit_of(board[i])] |= static_cast<uint16_t>(1u << rank_of(board[i]));
        used |= 1ull << board[i];
    }
    int n = 0;
    for (int c = 0; c < kNumCards; ++c) {
        if (!(used >> c & 1)) table.card[n++] = static_cast<Card>(c);
    }
    for (int i = 0; i < kLiveCards; ++i) {
        auto with_one = suits;
        with_one[suit_of(table.card[i])] |= static_cast<uint16_t>(1u << rank_of(table.card[i]));
        for (int j = i + 1; j < kLiveCards; ++j) {
            auto with_two = with_one;
            with_two[suit_of(table.card[j])] |= static_cast<uint16_t>(1u << rank_of(table.card[j]));
            table.value[i][j] = table.value[j][i] = evaluate_suit_masks(with_two);
        }
    }
}

void river_scores(const RiverTable& table, uint16_t score[kLiveCards][kLiveCards]) {
    // Rank every hand among all 1,081, then take back out the hands that
    // share a card with it, which the opponent cannot hold.
    std::array<HandValue, kLiveCards * (kLiveCards - 1) / 2> sorted;
    int n = 0;
    for (int i = 0; i < kLiveCards; ++i) {
        for (int j = i + 1; j < kLiveCards; ++j) sorted[n++] = table.value[i][j];
    }
    std::sort(sorted.begin(), sorted.end());
    for (int i = 0; i < kLiveCards; ++i) {
        for (int j = i + 1; j < kLiveCards; ++j) {
            const HandValue mine = table.value[i][j];
            const auto [first, last] = std::equal_range(sorted.begin(), sorted.end(), mine);
            int wins = static_cast<int>(first - sorted.begin());
            int ties = static_cast<int>(last - first) - 1;  // not counting this hand itself
            for (int k = 0; k < kLiveCards; ++k) {
                if (k == i || k == j) continue;
                wins -= (table.value[i][k] < mine) + (table.value[j][k] < mine);
                ties -= (table.value[i][k] == mine) + (table.value[j][k] == mine);
            }
            score[i][j] = static_cast<uint16_t>(2 * wins + ties);
        }
    }
}

void river_cluster_equity(const RiverTable& table, float equity[kLiveCards][kLiveCards][kOpponentClusters]) {
    static constexpr int kHands = kLiveCards * (kLiveCards - 1) / 2;
    struct Hand {
        uint8_t i, j, cluster;
        HandValue value;
    };
    std::array<Hand, kHands> hands;
    int n = 0;
    for (int i = 0; i < kLiveCards; ++i) {
        for (int j = i + 1; j < kLiveCards; ++j) {
            hands[n++] = {static_cast<uint8_t>(i), static_cast<uint8_t>(j),
                          static_cast<uint8_t>(opponent_cluster(table.card[i], table.card[j])), table.value[i][j]};
        }
    }
    // score[h][c] counts two per win and one per tie against cluster c.
    static thread_local std::array<std::array<uint16_t, kOpponentClusters>, kHands> score, total;
    for (auto& row : score) row.fill(0);
    for (auto& row : total) row.fill(0);
    for (int a = 0; a < kHands; ++a) {
        for (int b = a + 1; b < kHands; ++b) {
            const Hand &x = hands[a], &y = hands[b];
            if (x.i == y.i || x.i == y.j || x.j == y.i || x.j == y.j) continue;
            ++total[a][y.cluster];
            ++total[b][x.cluster];
            score[a][y.cluster] += static_cast<uint16_t>(x.value > y.value ? 2 : x.value == y.value);
            score[b][x.cluster] += static_cast<uint16_t>(y.value > x.value ? 2 : x.value == y.value);
        }
    }
    for (int h = 0; h < kHands; ++h) {
        for (int c = 0; c < kOpponentClusters; ++c) {
            equity[hands[h].i][hands[h].j][c] =
                total[h][c] ? static_cast<float>(score[h][c]) / (2.0f * static_cast<float>(total[h][c])) : 0.5f;
        }
    }
}

namespace {

// Calls fn(opponent hole cards, comparison) for every legal opponent hand.
template <class Fn>
void for_each_opponent(const Card* hole, const Card* board, Fn&& fn) {
    Card mine[7], theirs[7];
    uint64_t used = 1ull << hole[0] | 1ull << hole[1];
    for (int i = 0; i < 5; ++i) {
        mine[i + 2] = theirs[i + 2] = board[i];
        used |= 1ull << board[i];
    }
    mine[0] = hole[0], mine[1] = hole[1];
    const HandValue my_value = evaluate(mine, 7);
    for (int a = 0; a < kNumCards; ++a) {
        if (used >> a & 1) continue;
        for (int b = a + 1; b < kNumCards; ++b) {
            if (used >> b & 1) continue;
            theirs[0] = static_cast<Card>(a), theirs[1] = static_cast<Card>(b);
            const HandValue value = evaluate(theirs, 7);
            fn(theirs, my_value > value ? 1.0 : my_value == value ? 0.5 : 0.0);
        }
    }
}

}  // namespace

int hand_score(const Card* hole, const Card* board) {
    int score = 0;
    for_each_opponent(hole, board, [&](const Card*, double result) { score += static_cast<int>(2 * result); });
    return score;
}

std::array<double, kOpponentClusters> cluster_hand_strength(const Card* hole, const Card* board) {
    std::array<double, kOpponentClusters> sum{}, count{};
    for_each_opponent(hole, board, [&](const Card* theirs, double result) {
        const int c = opponent_cluster(theirs[0], theirs[1]);
        sum[c] += result;
        count[c] += 1;
    });
    for (int c = 0; c < kOpponentClusters; ++c) sum[c] = count[c] > 0 ? sum[c] / count[c] : 0.5;
    return sum;
}

}  // namespace poker
