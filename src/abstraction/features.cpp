#include "abstraction/features.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>

#include "abstraction/equity.h"
#include "abstraction/parallel.h"

namespace poker {

namespace {

// Bin of width 1/50 that a win probability of score / kMaxScore falls in.
int bin_of(int score) { return std::min(kHistogramBins - 1, score * kHistogramBins / kMaxScore); }

// Number of real hands a (hole, board) pair stands for: the 24 suit
// relabellings divided by those that leave both sets unchanged.
uint8_t orbit_size(const Card* hole, const Card* board, int board_cards) {
    std::array<uint16_t, 4> h{}, b{};
    for (int i = 0; i < 2; ++i) h[suit_of(hole[i])] |= static_cast<uint16_t>(1u << rank_of(hole[i]));
    for (int i = 0; i < board_cards; ++i) b[suit_of(board[i])] |= static_cast<uint16_t>(1u << rank_of(board[i]));
    std::array<int, 4> p{0, 1, 2, 3};
    int fixed = 0;
    do {
        bool same = true;
        for (int s = 0; s < 4; ++s) same = same && h[p[s]] == h[s] && b[p[s]] == b[s];
        fixed += same;
    } while (std::next_permutation(p.begin(), p.end()));
    return static_cast<uint8_t>(24 / fixed);
}

// Shared driver: for every canonical board of `board_cards` cards, lets
// `per_board` produce one feature row per hole-card pair.
template <class T, class PerBoard>
Features<T> build(int board_cards, int dim, int threads, PerBoard&& per_board) {
    const HandIndexer indexer({2, board_cards});
    Features<T> out;
    out.dim = dim;
    out.rows.assign(indexer.size() * static_cast<size_t>(dim), 0);
    out.weight.assign(indexer.size(), 0);
    const auto boards = canonical_boards(board_cards);
    parallel_for(boards.size(), threads, 1, [&](size_t begin, size_t end, int) {
        // rows[a][b] for hole cards a < b
        auto rows = std::make_unique<std::array<std::array<std::array<T, 64>, kNumCards>, kNumCards>>();
        for (size_t i = begin; i < end; ++i) {
            const auto& board = boards[i];
            per_board(board.data(), *rows);
            uint64_t used = 0;
            Card cards[7];
            for (int k = 0; k < board_cards; ++k) {
                used |= 1ull << board[k];
                cards[2 + k] = board[k];
            }
            for (int a = 0; a < kNumCards; ++a) {
                if (used >> a & 1) continue;
                for (int b = a + 1; b < kNumCards; ++b) {
                    if (used >> b & 1) continue;
                    cards[0] = static_cast<Card>(a), cards[1] = static_cast<Card>(b);
                    const uint64_t index = indexer.index(cards);
                    // Different boards never share an index, so no two
                    // threads write the same row.
                    std::copy_n((*rows)[a][b].begin(), dim, out.rows.begin() + static_cast<ptrdiff_t>(index) * dim);
                    out.weight[index] = orbit_size(cards, cards + 2, board_cards);
                }
            }
        }
    });
    return out;
}

// Adds the river outcome on `full_board` to the histogram of every hole pair.
template <class Rows>
void add_outcome(const Card* full_board, Rows& rows) {
    static thread_local RiverTable table;
    static thread_local uint16_t score[kLiveCards][kLiveCards];
    fill_river_table(full_board, table);
    river_scores(table, score);
    for (int i = 0; i < kLiveCards; ++i) {
        for (int j = i + 1; j < kLiveCards; ++j) ++rows[table.card[i]][table.card[j]][bin_of(score[i][j])];
    }
}

template <class Rows>
void clear(Rows& rows) {
    for (auto& a : rows) {
        for (auto& row : a) row.fill(0);
    }
}

// Turns each histogram into a running total.
template <class Rows>
void accumulate(Rows& rows) {
    for (auto& a : rows) {
        for (auto& row : a) {
            for (int k = 1; k < kHistogramBins; ++k) row[k] += row[k - 1];
        }
    }
}

}  // namespace

std::vector<std::vector<Card>> canonical_boards(int n) {
    std::vector<std::vector<Card>> out;
    std::vector<Card> cards(static_cast<size_t>(n));
    auto recurse = [&](auto&& self, int position, int first) -> void {
        if (position == n) {
            std::array<uint16_t, 4> suits{};
            for (const Card c : cards) suits[suit_of(c)] |= static_cast<uint16_t>(1u << rank_of(c));
            if (std::is_sorted(suits.begin(), suits.end(), std::greater<>())) out.push_back(cards);
            return;
        }
        for (int c = first; c < kNumCards; ++c) {
            cards[static_cast<size_t>(position)] = static_cast<Card>(c);
            self(self, position + 1, c + 1);
        }
    };
    recurse(recurse, 0, 0);
    return out;
}

Features<uint16_t> flop_features(int threads) {
    return build<uint16_t>(3, kHistogramBins, threads, [](const Card* flop, auto& rows) {
        clear(rows);
        const uint64_t used = 1ull << flop[0] | 1ull << flop[1] | 1ull << flop[2];
        Card board[5] = {flop[0], flop[1], flop[2]};
        for (int turn = 0; turn < kNumCards; ++turn) {
            if (used >> turn & 1) continue;
            for (int river = turn + 1; river < kNumCards; ++river) {
                if (used >> river & 1) continue;
                board[3] = static_cast<Card>(turn), board[4] = static_cast<Card>(river);
                add_outcome(board, rows);
            }
        }
        accumulate(rows);
    });
}

Features<uint8_t> turn_features(int threads) {
    return build<uint8_t>(4, kHistogramBins, threads, [](const Card* turn_board, auto& rows) {
        clear(rows);
        uint64_t used = 0;
        Card board[5];
        for (int k = 0; k < 4; ++k) used |= 1ull << (board[k] = turn_board[k]);
        for (int river = 0; river < kNumCards; ++river) {
            if (used >> river & 1) continue;
            board[4] = static_cast<Card>(river);
            add_outcome(board, rows);
        }
        accumulate(rows);
    });
}

Features<uint8_t> river_features(int threads) {
    return build<uint8_t>(5, kOpponentClusters, threads, [](const Card* board, auto& rows) {
        static thread_local RiverTable table;
        static thread_local float equity[kLiveCards][kLiveCards][kOpponentClusters];
        fill_river_table(board, table);
        river_cluster_equity(table, equity);
        for (int i = 0; i < kLiveCards; ++i) {
            for (int j = i + 1; j < kLiveCards; ++j) {
                for (int c = 0; c < kOpponentClusters; ++c) {
                    rows[table.card[i]][table.card[j]][c] = static_cast<uint8_t>(std::lround(equity[i][j][c] * 255));
                }
            }
        }
    });
}

std::vector<int> equity_histogram(const Card* hole, const Card* board, int board_cards) {
    std::vector<int> histogram(kHistogramBins, 0);
    uint64_t used = 1ull << hole[0] | 1ull << hole[1];
    Card full[5];
    for (int k = 0; k < board_cards; ++k) used |= 1ull << (full[k] = board[k]);
    auto recurse = [&](auto&& self, int position, int first) -> void {
        if (position == 5) {
            ++histogram[static_cast<size_t>(bin_of(hand_score(hole, full)))];
            return;
        }
        for (int c = first; c < kNumCards; ++c) {
            if (used >> c & 1) continue;
            full[position] = static_cast<Card>(c);
            self(self, position + 1, c + 1);
        }
    };
    recurse(recurse, board_cards, 0);
    return histogram;
}

}  // namespace poker
